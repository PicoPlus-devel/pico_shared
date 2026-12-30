// volumetune.cpp - plays the Volume tune (volumetune_gen.h) on the output the Volume setting
// controls. See volumetune.h.
#include "volumetune.h"
#include "volumetune_gen.h"
#include "FrensHelpers.h" // FRENS_VOLUME_CONTROL, external_audio.h, pwm_audio.h

namespace volumetune
{
    static Tune tune;
    static bool playing;

    void select(bool on)
    {
        if (on && !playing)
        {
            tune.reset();
        }
        playing = on;
    }

    void stop()
    {
        playing = false;
    }

    bool active()
    {
        return playing;
    }

    int16_t nextSample()
    {
        return tune.nextSample();
    }

    void pump()
    {
#if FRENS_VOLUME_CONTROL
        if (!playing)
        {
            return;
        }
#if USE_I2S_AUDIO == PICO_AUDIO_I2S_DRIVER_TLV320
        // The DAC's ring (1024 frames, 23 ms) is filled up; its DMA stops on its own, without
        // repeating old samples, once the tune stops.
        int frames = EXT_AUDIO_GET_FREE();
#else
        // Just below the 3/4 mark where pwm_audio_push() drops samples. A 60 fps menu then
        // never lets the ring fall below 1/4, where it would repeat them.
        int frames = (int)(PWM_AUDIO_RING_FRAMES * 3 / 4 - 32) - (int)pwm_audio_queued_frames();
#endif
        if (frames > 2048)
        {
            frames = 2048;
        }
        while (frames-- > 0)
        {
            const int16_t s = tune.nextSample();
#if USE_I2S_AUDIO == PICO_AUDIO_I2S_DRIVER_TLV320
            EXT_AUDIO_ENQUEUE_SAMPLE(s, s);
#else
            pwm_audio_push(s, s);
#endif
        }
#endif // FRENS_VOLUME_CONTROL
    }
}
