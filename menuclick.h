#ifndef __MENUCLICK_H__
#define __MENUCLICK_H__
// menuclick.h - the click of the graphical menu when a button is pressed (menu.cpp), an option
// that is off by default. A square wave of 6 ms that fades out: a direction ticks high, the
// other buttons sound lower. Integer code only, without SDK headers, so it can be rendered to
// a WAV on a PC.
#include <cstdint>

namespace menuclick
{
    constexpr int RATE = 44100;
    constexpr int LEN = RATE * 6 / 1000; // samples
    constexpr int AMP = 7000;

    class Click
    {
    public:
        void start(bool direction)
        {
            left = LEN;
            phase = 0;
            inc = (uint32_t)((direction ? 1800ull : 1100ull) * 0x100000000ull / RATE);
        }
        bool done() const { return left <= 0; }

        // The next mono sample at 44100 Hz; 0 once it is done
        int16_t nextSample()
        {
            if (done())
                return 0;
            const int a = AMP * left / LEN * left / LEN;
            const int s = phase & 0x80000000u ? -a : a;
            phase += inc;
            left--;
            return (int16_t)s;
        }

        // The same click for an output that rests at 0 (pwm_audio_push_level): between 0 and twice
        // the level, 0..65535
        uint16_t nextLevel()
        {
            const int s = nextSample();
            return s > 0 ? (uint16_t)(2 * s) : 0;
        }

    private:
        int left = 0;
        uint32_t phase = 0, inc = 0;
    };
}

#endif // __MENUCLICK_H__
