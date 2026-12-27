#ifndef HSTX_DATA_ISLAND_QUEUE_H
#define HSTX_DATA_ISLAND_QUEUE_H

#include "hstx_packet.h"

#include <stdbool.h>
#include <stdint.h>

/**
 * Initialize the Data Island queue and scheduler.
 */
void hstx_di_queue_init(void);

/**
 * Set the audio sample rate for packet timing.
 * @param sample_rate Audio sample rate in Hz (e.g. 44100, 48000)
 */
void hstx_di_queue_set_sample_rate(uint32_t sample_rate);

/**
 * Push a pre-encoded Data Island into the queue.
 * Returns true if successful, false if the queue is full.
 */
bool hstx_di_queue_push(const hstx_data_island_t *island);

/**
 * The next free place in the queue (HSTX_DATA_ISLAND_WORDS words), NULL if the queue is full, so that a
 * packet can be made in place. hstx_di_queue_commit() then adds it.
 */
uint32_t *hstx_di_queue_claim(void);
void hstx_di_queue_commit(void);

/**
 * Get the current number of items in the queue.
 */
uint32_t hstx_di_queue_get_level(void);

/**
 * Advance the Data Island scheduler by one scanline.
 * Must be called exactly once per scanline in the DMA ISR.
 */
void hstx_di_queue_tick(void);

/**
 * Get the next audio Data Island packet if the scheduler determines it's time.
 *
 * @return Pointer to 36-word HSTX data island, or NULL if no packet is due.
 */
const uint32_t *hstx_di_queue_get_audio_packet(void);

/**
 * Number of silence-packet fallbacks since boot (a packet was due but the
 * queue was empty). Monotonic; diff between reads to detect underruns.
 */
uint32_t hstx_di_queue_get_underrun_count(void);

/**
 * Underruns since the previous call to this function. The cumulative count
 * above includes everything before a producer started feeding the queue, so
 * sample this instead when the question is whether underruns are still
 * happening. Sampled once a second, it reads as underruns per second.
 */
uint32_t hstx_di_queue_get_underrun_delta(void);

#endif // HSTX_DATA_ISLAND_QUEUE_H
