// SPI LCD back-end, audio: the HDMI audio calls of hstx.h / hstx_data_island_queue.h on a board
// whose only sound output is the I2S DAC (external_audio.h).
//
// hstx_push_audio_sample() goes to the DAC. hstx_di_queue_get_level() reports the DAC's ring
// in HDMI terms (queued packets of 4 samples; the HDMI ring is as large as the I2S ring), so
// code that paces its audio on the HDMI queue keeps working.
#if PICO_RP2350
#include "hstx.h"
#include "pwm_audio.h"
#include "external_audio.h"

#if !EXT_AUDIO_IS_ENABLED
#error "the LCD back-end plays its sound on the I2S DAC: set USE_I2S_AUDIO in BoardConfigs.cmake"
#endif

#ifndef I2S_AUDIO_RING_SIZE
#define I2S_AUDIO_RING_SIZE 1024
#endif

static uint32_t audio_rate = 44100;

void __not_in_flash_func(hstx_push_audio_sample)(const int left, const int right)
{
    pwm_audio_push(left, right); // the PWM audio jack, if the board has one
    EXT_AUDIO_ENQUEUE_SAMPLE(left, right);
}

void pico_hdmi_set_audio_sample_rate(uint32_t sample_rate)
{
    // The DAC runs at the rate given to EXT_AUDIO_SETUP(); kept for pico_hdmi_get_audio_sample_rate().
    audio_rate = sample_rate;
}

uint32_t pico_hdmi_get_audio_sample_rate(void)
{
    return audio_rate;
}

void hstx_di_queue_init(void)
{
}

void hstx_di_queue_set_sample_rate(uint32_t sample_rate)
{
    (void)sample_rate;
}

bool hstx_di_queue_push(const hstx_data_island_t *island)
{
    // An encoded HDMI audio packet has nowhere to go.
    (void)island;
    return true;
}

uint32_t __not_in_flash_func(hstx_di_queue_get_level)(void)
{
    const int free = EXT_AUDIO_GET_FREE();
    const int used = (I2S_AUDIO_RING_SIZE - 1) - free;
    return used > 0 ? (uint32_t)used / 4u : 0u;
}

void hstx_di_queue_tick(void)
{
}

const uint32_t *hstx_di_queue_get_audio_packet(void)
{
    return 0;
}

uint32_t hstx_di_queue_get_underrun_count(void)
{
    return 0;
}

uint32_t hstx_di_queue_get_underrun_delta(void)
{
    return 0;
}
#endif
