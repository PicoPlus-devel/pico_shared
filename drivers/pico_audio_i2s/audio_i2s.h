

#ifndef _PICO_AUDIO_I2S_PIO_H
#define _PICO_AUDIO_I2S_PIO_H

#include "tlv320dac3100.h"
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/clocks.h"

#ifdef __cplusplus
extern "C" {
#endif
#define PICO_AUDIO_I2S_DRIVER_NONE 0         // No I2S driver
#define PICO_AUDIO_I2S_DRIVER_TLV320 1       // TLV320 DAC - Adafruit FruitJam
#define PICO_AUDIO_I2S_DRIVER_PCM5000A 2     // PCM5000A DAC - Pimoroni Pico Dv Demo base
#ifndef PICO_AUDIO_I2S_FREQ
#define PICO_AUDIO_I2S_FREQ 44100
#endif
#ifndef PICO_AUDIO_I2S_COUNT
#define PICO_AUDIO_I2S_COUNT 2
#endif

#ifndef PICO_AUDIO_I2S_DEBUG
#define PICO_AUDIO_I2S_DEBUG 0 // Set to 1 to enable debug output
#endif

// Note: PICO_AUDIO_I2S_RESET_PIN, PICO_AUDIO_I2S_INTERRUPT_PIN, and
// PICO_AUDIO_I2S_INTERRUPT_IS_BUTTON are defined in tlv320dac3100.h.
// Data pin, DIN or SDATA
#ifndef PICO_AUDIO_I2S_DATA_PIN
#define PICO_AUDIO_I2S_DATA_PIN 26
#endif

#ifndef PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED
#define PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0
#endif
// Note:  BCK is also known as BCLK
//        LRCLK is also known as WS (Word Select), WSEL, WCLK
// PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED == 0: BASE = BCK, BASE + 1 = LRCLK 
// PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED == 1: BASE = LRCLK, BASE + 1 = BCK
#ifndef PICO_AUDIO_I2S_CLOCK_PIN_BASE
#define PICO_AUDIO_I2S_CLOCK_PIN_BASE 27
#endif
#ifndef PICO_AUDIO_I2S_PIO
#define PICO_AUDIO_I2S_PIO 0
#endif

// DC blocking filter: removes DC offset so DACs without built-in DC blocking
// (e.g. PCM5102A) output a properly centered AC waveform.
// Uses a leaky integrator to track and subtract the running average.
// Shift 10 ≈ 7 Hz cutoff at 44100 Hz. Higher = more bass preserved, slower response.
#ifndef I2S_AUDIO_COMPENSATE_DC_OFFSET
#define I2S_AUDIO_COMPENSATE_DC_OFFSET 0
#endif
#ifndef I2S_DC_FILTER_SHIFT
#define I2S_DC_FILTER_SHIFT 10
#endif
#ifndef I2S_AUDIO_RING_SIZE
#define I2S_AUDIO_RING_SIZE (1024) // size of the audio ring buffer (must be a multiple of DMA_BLOCK_SIZE)
#endif
#define AUDIO_RING_MASK (I2S_AUDIO_RING_SIZE - 1)
#define DMA_BLOCK_SIZE (128) // size of each DMA block transfer

#define TLV320_HEADPHONE_NOTCONNECTED 0b00 // Headphone not connected
#define TLV320_HEADPHONE_CONNECTED 0b01     // Headphone connected
#define TLV320_HEADPHONE_CONNECTED_WITH_MIC 0b11 // Headphone connected with microphone

typedef struct {
    int sm;      // State machine index
    PIO pio;     // PIO instance (e.g., pio0 or pio1)
    int dma_chan; // DMA channel for audio transfer
} audio_i2s_hw_t;
// enum headphone_toggle_t is defined in tlv320dac3100.h
audio_i2s_hw_t *audio_i2s_setup(int driver, int freqHZ, int dmachan);
void audio_i2s_update_pio_frequency(uint32_t sample_freq);
void audio_i2s_out_32(uint32_t sample32);
void audio_i2s_enqueue_sample(uint32_t sample32);
enum headphone_toggle_t audio_i2s_poll_headphone_status();
int audio_i2s_get_freebuffer_size();
int audio_i2s_get_queued(void);
bool audio_i2s_active(void);
int audio_i2s_get_fill_permille();
void audio_i2s_disable() ;
bool audio_i2s_dacError();
void audio_i2s_muteInternalSpeaker(bool mute);
void audio_i2s_setVolume(int8_t level);



#ifdef __cplusplus
}
#endif

#endif //_PICO_AUDIO_I2S_PIO_H
