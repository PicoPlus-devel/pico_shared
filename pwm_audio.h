#ifndef __PWM_AUDIO_H__
#define __PWM_AUDIO_H__
/*
 * pwm_audio - stereo PWM audio output, fed with the same samples as HDMI.
 *
 * Boards with an RC-filtered PWM audio jack (Olimex RP2040-PICO-PC: left on
 * GPIO28, right on GPIO27) set PWM_AUDIO_PIN_L / PWM_AUDIO_PIN_R in
 * BoardConfigs.cmake. hstx_push_audio_sample() hands every sample to
 * pwm_audio_push() as well, so HDMI and the jack play at the same time.
 *
 * Samples go through a single-producer ring (core1 resampler, or the menu
 * wav player on core0) to the PWM wrap interrupt on the core that called
 * pwm_audio_init(); the PWM carrier runs at the sample rate. Playback starts
 * once the ring is half full. When the fill leaves the 1/4..3/4 band, one
 * sample is dropped or repeated, which absorbs the small rate difference
 * between the HDMI audio clock and clk_sys. That band must be wider than the
 * largest burst a producer pushes at once: several emulators push a whole
 * frame (882 samples at 50 Hz), hence a 2048-frame ring.
 * When no samples arrive (menu, pause) the stereo jack holds the last value. A single
 * speaker (PWM_AUDIO_PIN_R < 0, the PicoPocket's) gets no duty cycle while nothing plays:
 * its output ramps down to 0, and back up to the sound's level before playback starts
 * again, along a 93 ms S-curve each way, so that neither pops. A short sound can start and
 * end at 0 instead (pwm_audio_push_level(), the menu's click): no ramps, and no duty cycle
 * before or after it.
 *
 * Volume: pwm_audio_set_volume() takes the Volume setting (settings.volumeLevel,
 * -63..+23 in dB steps, the scale of the Fruit Jam DAC). Level 16, the default,
 * plays at the level the output always had; -63 is silent.
 */
#include <stdint.h>
#include <stdbool.h>

#ifndef PWM_AUDIO_PIN_L
#define PWM_AUDIO_PIN_L -1
#endif
#ifndef PWM_AUDIO_PIN_R
#define PWM_AUDIO_PIN_R -1
#endif
#define PWM_AUDIO_IS_ENABLED (PWM_AUDIO_PIN_L >= 0)

#ifdef __cplusplus
extern "C" {
#endif

#if PWM_AUDIO_IS_ENABLED
/* Ring size in frames, and the level the LCD apps keep it at. */
#define PWM_AUDIO_RING_FRAMES 2048u
#define PWM_AUDIO_TARGET_FRAMES (PWM_AUDIO_RING_FRAMES / 2u)
/* Frames waiting to be played; either core. */
uint32_t pwm_audio_queued_frames(void);
/* Call on core0 after the system clock is final. */
void pwm_audio_init(uint32_t sample_rate);
/* Signed 16-bit samples. Safe from either core, one producer at a time. */
void pwm_audio_push(int left, int right);
#if PWM_AUDIO_PIN_R < 0
/* One speaker: a sample of a short sound that rests at 0, 0 (off) .. 65535, and the start of
   that sound, as soon as the speaker is off. Other samples are dropped until it has ended. */
void pwm_audio_push_level(uint32_t level);
void pwm_audio_play_levels(void);
#endif
/* Volume in dB steps, -63 (silent) .. +23; 16 = the output's original level.
   May be called before pwm_audio_init(). */
void pwm_audio_set_volume(int level);
#else
/* No PWM jack: no-ops that compile away, so hstx_push_audio_sample(), which
   runs from SRAM, does not call into flash for every sample. */
static inline void pwm_audio_init(uint32_t sample_rate) { (void)sample_rate; }
static inline void pwm_audio_push(int left, int right) { (void)left; (void)right; }
static inline void pwm_audio_set_volume(int level) { (void)level; }
#endif

#ifdef __cplusplus
}
#endif
#endif // __PWM_AUDIO_H__
