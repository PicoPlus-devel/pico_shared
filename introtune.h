#ifndef __INTROTUNE_H__
#define __INTROTUNE_H__
// introtune.h - the tune played once with the splash screen of the graphical menu (menu.cpp).
//
// An original 8-bit style fanfare (written for this; no existing music), synthesised from note
// lists in flash with integer code only, with the voices of a NES: two pulses (25 % the melody,
// 12.5 % the second voice, which ends in an arpeggio), a 4-bit stepped triangle bass, and drums
// from a 15-bit noise LFSR. A run-up and three bars at 150 bpm: C, A flat - B flat, C. 5.2 s.
// Plain C++ without SDK headers, so it can be rendered to a WAV on a PC to listen to it.
#include "volumetune_gen.h" // incFor(), tri4(), RATE
#include <cstdint>

namespace introtune
{
    constexpr uint32_t STEP = volumetune::RATE * 60 / 150 / 4; // one sixteenth: 4410 samples, 0.1 s
    constexpr int STEPS = 4 + 3 * 16;

    // MIDI note numbers of the notes used
    enum : uint8_t
    {
        G2 = 43, Ab2 = 44, Bb2 = 46, B2 = 47, C3 = 48, G3 = 55, Ab3 = 56, Bb3 = 58,
        C4 = 60, Eb4 = 63, E4 = 64, F4 = 65, G4 = 67, Ab4 = 68, Bb4 = 70, B4 = 71,
        C5 = 72, D5 = 74, Eb5 = 75, E5 = 76, F5 = 77, G5 = 79,
        ARP = 255, // the last chord: C E G C, one after the other
    };
    struct Note
    {
        uint8_t midi; // 0 = rest
        uint8_t len;  // in sixteenths
    };
    static constexpr Note kLead[] = {
        {G3, 1}, {C4, 1}, {E4, 1}, {G4, 1},                                        // the run-up
        {C5, 3}, {G4, 1}, {C5, 2}, {D5, 2}, {E5, 4}, {D5, 2}, {E5, 2},             // C
        {Eb5, 3}, {C5, 1}, {Ab4, 2}, {Eb5, 2}, {F5, 3}, {D5, 1}, {Bb4, 2}, {F5, 2}, // A flat, B flat
        {G5, 12}, {0, 4},                                                          // C
    };
    static constexpr Note kSecond[] = {
        {0, 4},
        {E4, 3}, {E4, 1}, {E4, 2}, {G4, 2}, {C5, 4}, {B4, 2}, {C5, 2},
        {C5, 3}, {Ab4, 1}, {Eb4, 2}, {C5, 2}, {D5, 3}, {Bb4, 1}, {F4, 2}, {D5, 2},
        {ARP, 14}, {0, 2},
    };
    static constexpr Note kBass[] = {
        {0, 4},
        {C3, 2}, {C3, 2}, {G2, 2}, {G2, 2}, {C3, 2}, {C3, 2}, {G2, 2}, {B2, 2},
        {Ab2, 2}, {Ab3, 2}, {Ab2, 2}, {Ab3, 2}, {Bb2, 2}, {Bb3, 2}, {Bb2, 2}, {Bb3, 2},
        {C3, 2}, {G2, 2}, {C3, 8}, {0, 4},
    };
    // K kick, S snare, h hi-hat, C kick and cymbal
    static constexpr char kDrums[] = "..SS" "K.h.S.h.K.K.S.h." "K.h.S.h.K.h.SSSS" "C...............";

    template <int N>
    constexpr int steps(const Note (&notes)[N])
    {
        int s = 0;
        for (const Note &n : notes)
            s += n.len;
        return s;
    }
    static_assert(steps(kLead) == STEPS && steps(kSecond) == STEPS && steps(kBass) == STEPS && sizeof(kDrums) == STEPS + 1,
                  "every voice must fill the tune exactly");

    struct IncTable
    {
        uint32_t v[G5 + 1];
        constexpr IncTable() : v()
        {
            for (int n = G2; n <= G5; ++n)
                v[n] = volumetune::incFor(n);
        }
    };
    static constexpr IncTable kInc{};
    static constexpr uint8_t kChord[4] = {C4, E4, G4, C5};

    class Tune
    {
    public:
        bool done() const { return step >= STEPS || !gain; }
        // Fades out in 46 ms instead of playing on
        void release() { fade = 16; }

        // The next mono sample at 44100 Hz; 0 once it is done
        int16_t nextSample()
        {
            if (done())
                return 0;
            if (stepPos == 0)
                startStep();
            int s = pulse(lead, 0x40000000u, true) + pulse(second, 0x20000000u, false);
            if (bass.pos < bass.sound)
            {
                // The triangle has no envelope; its last 5 ms fade, or it would click
                const uint32_t left = bass.sound - bass.pos++;
                s += volumetune::tri4(bass.phase) * 400 * (int)(left < 220 ? left : 220) / 220;
                bass.phase += bass.inc;
            }
            s += drums();
            if (++stepPos == STEP)
            {
                stepPos = 0;
                step++;
            }
            s = s * (gain >> 4) >> 11; // gain: 15 bits
            gain = gain > fade ? gain - fade : 0;
            return (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
        }

    private:
        struct Voice
        {
            uint32_t sound = 0, pos = 0, phase = 0, inc = 0;
            int32_t env = 0, envStep = 0;
            int idx = 0, left = 0;
            bool arp = false;
        };

        // A pulse without its DC part: high for `duty` of the period
        int pulse(Voice &v, uint32_t duty, bool vibrato)
        {
            if (v.pos >= v.sound)
                return 0;
            uint32_t inc = v.inc;
            if (v.arp) // the next note of the chord every 1/60 s
                inc = kInc.v[kChord[v.pos / 735 % 4]];
            else if (vibrato && v.pos > 2 * STEP) // 5.5 Hz, 0.6 %
            {
                const uint32_t lfo = (v.pos - 2 * STEP) * 97392u;
                const int t = (int)(lfo >> 23), w = t < 128 ? t : t < 384 ? 256 - t : t - 512; // -128..128
                inc += (int32_t)(inc >> 14) * w * 3 / 4;
            }
            const int a = v.env >> 14, high = a - (int)((int64_t)a * duty >> 32);
            const int s = v.phase < duty ? high : high - a;
            v.phase += inc;
            v.env -= v.envStep;
            v.pos++;
            return s;
        }

        int drums()
        {
            int s = 0;
            if (kickPos < volumetune::KICK_LEN)
            {
                s += volumetune::tri4(kickPhase) * (int)(8000 - 8000 * kickPos / volumetune::KICK_LEN) / 15;
                kickPhase += kickInc;
                kickInc -= kickInc >> 12;
                kickPos++;
            }
            if (noisePos < noiseLen)
            {
                if (++noiseTick >= noiseDiv)
                {
                    noiseTick = 0;
                    lfsr = lfsr >> 1 | ((lfsr ^ lfsr >> 1) & 1u) << 14;
                }
                // Falls fast at first, then slowly
                const int left = (int)((noiseLen - noisePos) * 256 / noiseLen);
                const int a = noiseAmp * left / 256 * left / 256;
                s += (lfsr & 1u) ? a : -a;
                noisePos++;
            }
            return s;
        }

        void note(Voice &v, const Note *notes, int amp, int endAmp)
        {
            if (!v.left)
            {
                const Note &n = notes[v.idx++];
                const uint32_t len = n.len * STEP;
                v.left = n.len;
                v.arp = n.midi == ARP;
                v.sound = n.midi ? len - (n.len > 2 ? STEP / 4 : len / 8) : 0; // a gap keeps repeated notes apart
                v.pos = 0;
                v.inc = n.midi && !v.arp ? kInc.v[n.midi] : 0;
                v.env = amp << 14;
                // A long note ends in silence, a short one keeps most of its level
                v.envStep = v.sound ? ((amp - (n.len > 8 ? 0 : endAmp)) << 14) / (int32_t)v.sound : 0;
            }
            v.left--;
        }

        void startStep()
        {
            note(lead, kLead, 10500, 6000);
            note(second, kSecond, 6500, 3500);
            note(bass, kBass, 0, 0);
            const char d = kDrums[step];
            if (d == 'K' || d == 'C')
            {
                kickPos = 0;
                kickPhase = 0;
                kickInc = volumetune::KICK_INC;
            }
            if (d == 'S' || d == 'h' || d == 'C')
            {
                noisePos = 0;
                noiseLen = d == 'S' ? 4400 : d == 'h' ? 1200 : 40000;
                noiseDiv = d == 'S' ? 3 : d == 'h' ? 1 : 2;
                noiseAmp = d == 'S' ? 5000 : d == 'h' ? 2200 : 5500;
            }
        }

        uint32_t stepPos = 0; // sample within the current sixteenth
        int step = 0;
        int gain = 32767, fade = 0;
        Voice lead, second, bass;
        uint32_t kickPos = volumetune::KICK_LEN, kickPhase = 0, kickInc = 0;
        uint32_t noisePos = 0, noiseLen = 0, noiseTick = 0, noiseDiv = 1;
        int noiseAmp = 0;
        uint32_t lfsr = 1;
    };
}

#endif // __INTROTUNE_H__
