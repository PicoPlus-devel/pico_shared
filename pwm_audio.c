// pwm_audio.c - stereo PWM audio output fed with the HDMI samples, see pwm_audio.h
#include "pwm_audio.h"

#if PWM_AUDIO_IS_ENABLED
#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "hardware/irq.h"
#include "hardware/clocks.h"
#include "hardware/sync.h"
#include <math.h>

#define RING_SIZE PWM_AUDIO_RING_FRAMES /* power of two */
#define RING_MASK (RING_SIZE - 1u)

static uint32_t ring[RING_SIZE];        /* duty values: left low 16 bits, right high 16 */
static volatile uint32_t wr_idx;        /* written by the producer only */
static volatile uint32_t rd_idx;        /* written by the interrupt only */
static uint32_t wrap_top;               /* PWM counter top: clk_sys / sample rate - 1 */
static uint slice_l, slice_r;
static volatile bool playing;           /* false: holding, waiting for half a ring; read by the producer */
static bool initialized;
/* Volume as a Q14 gain, 16384 = the original level (Volume 16). Read by the
   producer for every sample, written by pwm_audio_set_volume(). */
#define GAIN_ONE 16384
static volatile int32_t gain_q14 = GAIN_ONE;

#if PICO_RP2350
/* The apps push a whole frame of samples at once (735), and hstx_paceFrame() lets one frame
   in about 344 take two ticks: 33 ms without new samples, 1470 of them. The ring has to last
   that long. So when a push finds less than LEVEL_SHORT, what is missing to LEVEL_ENOUGH is
   made up for by playing one sample in ADJUST twice, in about two seconds. An app that keeps
   the ring at PWM_AUDIO_TARGET_FRAMES itself stays above LEVEL_SHORT. Above LEVEL_HIGH one
   sample in ADJUST is left out. */
#define LEVEL_SHORT 896u
#define LEVEL_ENOUGH 1280u
#define LEVEL_HIGH (RING_SIZE - 32u)
#define LEVEL_EMPTY 384u /* nearly empty: every sample twice */
#define ADJUST 128u /* power of two */
static uint32_t adjust;  /* samples since the last one, modulo ADJUST */
static uint32_t missing; /* samples still to be played twice */
#else
#define LEVEL_EMPTY (RING_SIZE / 4)
#endif

#if PWM_AUDIO_PIN_R < 0
/* One transistor-driven speaker (the PicoPocket's): no duty cycle is held on it while
   nothing plays. Silence plays at half the duty cycle, so going from one to the other in
   one step pops. The output ramps instead, along an S-curve (smoothstep) of RAMP_TICKS
   samples (93 ms at 44.1 kHz), which starts and ends without a corner: down to 0 when the
   ring runs dry (the producer pauses, as an app does while its menu is open), and up to
   the first sample queued before playback starts. While it ramps up the ring fills, and
   the producer's newest samples are dropped once it is three quarters full. */
#define RAMP_SHIFT 12u
#define RAMP_TICKS (1u << RAMP_SHIFT)
static uint32_t duty;      /* the duty cycle written last */
static uint32_t ramp_from; /* the ramp under way: from this duty cycle ... */
static uint32_t ramp_to;   /* ... to this one ... */
static uint32_t ramp_pos;  /* ... RAMP_TICKS samples long, at this sample */
static volatile bool from_zero; /* the ring holds a short sound that rests at 0 (pwm_audio_push_level) */
static uint32_t levels;    /* its samples that are not handed over yet */
static uint32_t rest_wr;   /* wr_idx while less than half a ring waits ... */
static uint32_t rest_ticks; /* ... and for how many samples it has been there */

static inline void __not_in_flash_func(write_duty)(uint32_t d)
{
    duty = d;
    pwm_hw->slice[slice_l].cc = (PWM_AUDIO_PIN_L & 1) ? (d << 16) : d;
}

/* One sample of the ramp to `target`; a new target starts a new ramp from where the
   output is. */
static inline void __not_in_flash_func(ramp_tick)(uint32_t target)
{
    if (target != ramp_to)
    {
        ramp_from = duty;
        ramp_to = target;
        ramp_pos = 0;
    }
    if (++ramp_pos >= RAMP_TICKS)
    {
        write_duty(target);
        return;
    }
    /* smoothstep, Q15: s = x * x * (3 - 2x) */
    const uint32_t x = ramp_pos << (15u - RAMP_SHIFT);
    const uint32_t s = ((x * x) >> 15) * (3u * 32768u - 2u * x) >> 15;
    write_duty((uint32_t)((int32_t)ramp_from + (((int32_t)(ramp_to - ramp_from) * (int32_t)s) >> 15)));
}
#endif

static void __not_in_flash_func(pwm_audio_irq)(void)
{
    pwm_clear_irq(slice_l);
    uint32_t r = rd_idx;
    uint32_t fill = wr_idx - r;
    if (!playing)
    {
#if PWM_AUDIO_PIN_R < 0
        /* The last frame before the producer paused: too little to start with. Left out, or
           the speaker would be held at its level for as long as the pause lasts. */
        if (fill && fill < RING_SIZE / 2 && !from_zero)
        {
            if (r + fill != rest_wr)
            {
                rest_wr = r + fill;
                rest_ticks = 0;
            }
            else if (++rest_ticks >= RAMP_TICKS)
            {
                rd_idx = r = rest_wr;
                fill = 0;
            }
        }
        /* Ramp to the sample that playback starts with, or to 0 while nothing is queued. */
        const uint32_t target = fill && !from_zero ? (ring[r & RING_MASK] & 0xffffu) : 0;
        if (duty != target)
        {
            ramp_tick(target);
            return;
        }
        if (from_zero ? fill == 0 : fill < RING_SIZE / 2)
#else
        if (fill < RING_SIZE / 2)
#endif
            return;                     /* keep holding the last value */
        playing = true;
    }
    if (fill == 0)
    {
        /* Stereo jack: holds the last value. One speaker: ramps down to 0 from the next
           sample on (above), a new ramp from the last sample played. */
        playing = false;
#if PWM_AUDIO_PIN_R < 0
        ramp_to = UINT32_MAX;
        from_zero = false;
#endif
        return;
    }
    uint32_t v = ring[r & RING_MASK];
    rd_idx = r + 1;
#if PWM_AUDIO_PIN_R < 0
    duty = v & 0xffffu;
#endif
    /* One write sets both channels of each slice. The other channel of each
       slice drives a pin that is not in PWM function, so it has no effect. */
    const uint32_t swapped = (v << 16) | (v >> 16);
    pwm_hw->slice[slice_l].cc = (PWM_AUDIO_PIN_L & 1) ? swapped : v;
    if (slice_r != slice_l)
        pwm_hw->slice[slice_r].cc = (PWM_AUDIO_PIN_R & 1) ? v : swapped;
}

uint32_t __not_in_flash_func(pwm_audio_queued_frames)(void)
{
    // Read the consumer cursor first; either core can ask for the level.
    const uint32_t r = rd_idx;
    const uint32_t fill = wr_idx - r;
    return fill <= RING_SIZE ? fill : RING_SIZE;
}

static inline uint32_t to_duty(int s)
{
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    return ((uint32_t)(s + 32768) * wrap_top) >> 16;
}

static inline int clamp16(int s)
{
    if (s > 32767) return 32767;
    if (s < -32768) return -32768;
    return s;
}

void __not_in_flash_func(pwm_audio_push)(int left, int right)
{
    if (!initialized)
        return;
#if PWM_AUDIO_PIN_R < 0
    if (from_zero)
        return;                         /* a short sound first, a few ms */
#endif
    uint32_t w = wr_idx;
    uint32_t fill = w - rd_idx;
#if PICO_RP2350
    if (fill >= (playing ? RING_SIZE - 2u : RING_SIZE * 3 / 4))
        return;                         /* producer ahead: drop this sample */
    bool twice = false;
    if (!playing)
        missing = 0;
    else if (!missing && fill < LEVEL_SHORT)
        missing = LEVEL_ENOUGH - fill;
    if (playing && (missing || fill > LEVEL_HIGH) && (++adjust & (ADJUST - 1u)) == 0)
    {
        if (fill > LEVEL_HIGH)
            return;
        missing--;
        twice = true;
    }
#else
    const bool twice = false;
    if (fill >= RING_SIZE * 3 / 4)
        return;                         /* producer ahead: drop this sample */
#endif
    /* Clamped to 16 bits first, so the product with the gain (at most about
       2.24 in Q14, Volume +23) stays within 32 bits. to_duty() clips the result. */
    const int32_t g = gain_q14;
    /* left duty in the low half, right in the high half (see the irq) */
#if PWM_AUDIO_PIN_R >= 0
    uint32_t v = to_duty((clamp16(left) * g) >> 14) | (to_duty((clamp16(right) * g) >> 14) << 16);
#else
    // One speaker: the mix of both channels at 75 %, the level of Volume 16.
    uint32_t v = to_duty(((clamp16(left) + clamp16(right)) * 3 / 8 * g) >> 14);
#endif
    ring[w & RING_MASK] = v;
    w++;
    if (twice || (playing && fill < LEVEL_EMPTY))
    {
        ring[w & RING_MASK] = v;        /* producer behind: repeat this sample */
        w++;
    }
    __dmb();
    wr_idx = w;
}

#if PWM_AUDIO_PIN_R < 0
void pwm_audio_push_level(uint32_t level)
{
    if (!initialized || (playing && !from_zero))
        return;                         /* something else is playing */
    const uint32_t w = wr_idx + levels;
    if (w - rd_idx >= RING_SIZE * 3 / 4)
        return;
    /* 75 % and the gain, as pwm_audio_push(); the level is twice the amplitude, at most 65535 */
    level = level * 3 / 4 * (uint32_t)gain_q14 >> 14;
    if (level > 65535)
        level = 65535;
    ring[w & RING_MASK] = level * wrap_top >> 16;
    levels++;
}

void pwm_audio_play_levels(void)
{
    if (!levels)
        return;
    from_zero = true;
    __dmb();
    wr_idx += levels;                   /* in one go: the interrupt never finds half a sound */
    levels = 0;
}
#endif

void pwm_audio_set_volume(int level)
{
    if (level > 23)
        level = 23;
    /* The lowest step mutes. Level 16 is unity gain, so a settings file from
       before the Volume setting (which holds 16) sounds as it did. */
    gain_q14 = (level <= -63) ? 0 : (int32_t)lroundf(GAIN_ONE * powf(10.0f, (float)(level - 16) / 20.0f));
}

void pwm_audio_init(uint32_t sample_rate)
{
    if (initialized)
        return;
#if defined(PWM_AUDIO_SMPS_PIN) && PWM_AUDIO_SMPS_PIN >= 0
    /* Pico / Pico 2: GPIO23 high puts the SMPS in PWM mode; its default
       power-save mode adds audible hiss to the PWM output. */
    gpio_init(PWM_AUDIO_SMPS_PIN);
    gpio_set_dir(PWM_AUDIO_SMPS_PIN, GPIO_OUT);
    gpio_put(PWM_AUDIO_SMPS_PIN, 1);
#endif
    wrap_top = clock_get_hz(clk_sys) / sample_rate - 1;
#if PWM_AUDIO_PIN_R < 0
    duty = ramp_from = 0; /* the level set below */
    ramp_to = UINT32_MAX; /* no ramp yet */
    ramp_pos = 0;
#endif
    slice_l = pwm_gpio_to_slice_num(PWM_AUDIO_PIN_L);
#if PWM_AUDIO_PIN_R >= 0
    slice_r = pwm_gpio_to_slice_num(PWM_AUDIO_PIN_R);
#else
    slice_r = slice_l; // one physical speaker; no second pin to configure
#endif
    pwm_config cfg = pwm_get_default_config();
    pwm_config_set_clkdiv_int(&cfg, 1);
    pwm_config_set_wrap(&cfg, wrap_top);
    pwm_init(slice_l, &cfg, false);
    if (slice_r != slice_l)
        pwm_init(slice_r, &cfg, false);
#if PWM_AUDIO_PIN_R >= 0
    pwm_set_gpio_level(PWM_AUDIO_PIN_L, wrap_top / 2);
#else
    pwm_set_gpio_level(PWM_AUDIO_PIN_L, 0);
#endif
    gpio_set_function(PWM_AUDIO_PIN_L, GPIO_FUNC_PWM);
#if PWM_AUDIO_PIN_R >= 0
    pwm_set_gpio_level(PWM_AUDIO_PIN_R, wrap_top / 2);
    gpio_set_function(PWM_AUDIO_PIN_R, GPIO_FUNC_PWM);
#endif
    wr_idx = rd_idx = 0;
    playing = false;
    pwm_clear_irq(slice_l);
    pwm_set_irq_enabled(slice_l, true);
    irq_add_shared_handler(PWM_DEFAULT_IRQ_NUM(), pwm_audio_irq, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    irq_set_enabled(PWM_DEFAULT_IRQ_NUM(), true);
    initialized = true;
    /* Start both slices in the same cycle without touching the enable bits of
       other slices (pwm_set_mask_enabled() would clear them). */
    hw_set_bits(&pwm_hw->en, (1u << slice_l) | (1u << slice_r));
}

#endif // PWM_AUDIO_IS_ENABLED
