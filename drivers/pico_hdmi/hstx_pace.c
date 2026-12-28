// Frame pacing on video_frame_count, shared by the HDMI back-end (hstx.c) and the LCD back-end
// (drivers/pico_lcd), which both count frames at 60 Hz.
#if PICO_RP2350
#include "pico/stdlib.h"
#include "hstx.h"

void hstx_waitForVSync(void)
{
    // Wait until the frame counter advances, indicating a new vsync edge.
    // video_frame_count is incremented exactly once per frame in the DMA ISR
    // on core1 (video_output.c), so this guarantees one-frame synchronization
    // without the race conditions of a bool flag approach.
    uint32_t current = video_frame_count;
    while (video_frame_count == current)
    {
        tight_loop_contents();
    }
}

static uint32_t target_frame = 0;

static void pace(bool init, uint32_t step)
{
    if (init)
        target_frame = video_frame_count;
    // If the caller overran a frame, resync to the current counter instead of
    // stalling, which would otherwise harmonic-lock the loop to 30fps.
    target_frame += step;
    int32_t lag = (int32_t)(video_frame_count - target_frame);
    if (lag < 0)
    {
        // On schedule: wait for the target tick. Signed comparison, not !=:
        // robust even if the counter ever steps past target_frame between
        // checks (a != loop would spin until wrap).
        while ((int32_t)(video_frame_count - target_frame) < 0)
        {
            tight_loop_contents();
        }
    }
    else if (lag > 0)
    {
        // More than one full frame behind: drop the missed frames.
        target_frame = video_frame_count;
    }
    // lag == 0 — a vsync tick landed inside this frame's execution. Do NOT
    // resync: that forgets the tick phase, and in heavy scenes (frame time
    // close to the tick period) nearly every frame spans a tick, so the
    // resync path would let the loop free-run at raw emulation speed
    // (observed: 62/63 fps in Aero Blasters gameplay). Leaving target_frame
    // alone means this frame consumed exactly its one tick and the next call
    // waits as usual — overspeed is impossible, and a genuinely slow frame
    // still passes through without stalling (no 30fps harmonic lock).
}

// One frame per frame of the display, 60 Hz. The sinks play 735 samples in that time, so a caller
// that sends as many never leaves them without sound, as the double frame below does.
void hstx_paceVsync(bool init)
{
    pace(init, 1);
}

void hstx_paceFrame(bool init)
{
    // Slack-aware pacing to true PCE NTSC rate (59.8261 Hz), not the HDMI
    // signal's 60 Hz. video_frame_count ticks at 60 Hz, so on average we wait
    // 60/59.8261 ≈ 1.00291 vsyncs per emulator frame: most calls advance by 1,
    // and roughly once every 344 frames (~5.7s) we advance by 2 — invisible to
    // the eye but it brings game-side per-vsync logic (music tempo, bullet
    // velocity) into agreement with native PCE timing. The frame of 2 needs
    // 1470 samples of sound: see Frens::PaceFrames60fps().
    static uint32_t pace_accum = 0;   // scaled by 10000
    if (init)
        pace_accum = 0;
    // accum += 60.0 / 59.8261, both scaled by 10000.
    pace_accum += 600000u;
    uint32_t step = pace_accum / 598261u;   // 1 or 2
    pace_accum -= step * 598261u;
    pace(init, step);
}

uint32_t hstx_getframecounter(void)
{
    return video_frame_count;
}
#endif
