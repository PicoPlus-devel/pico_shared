#ifndef __VOLUMETUNE_GEN_H__
#define __VOLUMETUNE_GEN_H__
// volumetune_gen.h - the generator of the Volume tune (see volumetune.h). Internal to
// volumetune.cpp. Plain C++ without SDK headers, so the same code can be rendered to a WAV
// on a PC to listen to it.
//
// An original 8-bit style loop (written for this; no existing music), synthesised from note
// lists in flash, integer only, so it runs on the RP2040 as well. NES-style voices: a 25 %
// pulse lead, a 4-bit stepped triangle bass, and drums (a pitch-dropping triangle kick, snare
// and hi-hat from a 15-bit noise LFSR). 8 bars in C major at 140 bpm over C-Am-F-G, about
// 13.7 s per loop. One mono sample per call at 44100 Hz (DVIAUDIOFREQ).
#include <cstdint>

namespace volumetune
{
    constexpr uint32_t RATE = 44100;               // DVIAUDIOFREQ: the rate of the DAC and the PWM output
    constexpr uint32_t STEP = RATE * 60 / 140 / 4; // one sixteenth note at 140 bpm: 4725 samples
    constexpr int STEPS = 8 * 16;                  // the loop: 8 bars of 16 sixteenths

    // Phase increment per sample of MIDI note n (32-bit phase), computed by the compiler.
    constexpr uint32_t incFor(int n)
    {
        double f = 440.0;
        for (int i = 69; i < n; ++i)
            f *= 1.0594630943592953;
        for (int i = n; i < 69; ++i)
            f /= 1.0594630943592953;
        return (uint32_t)(f * 4294967296.0 / RATE + 0.5);
    }
    struct IncTable
    {
        uint32_t v[128];
        constexpr IncTable() : v()
        {
            for (int n = 0; n < 128; ++n)
                v[n] = incFor(n);
        }
    };
    static constexpr IncTable kInc{};

    // MIDI note numbers of the notes used
    enum : uint8_t
    {
        F2 = 41, G2 = 43, A2 = 45, C3 = 48,
        C5 = 72, D5 = 74, E5 = 76, F5 = 77, G5 = 79, A5 = 81, B5 = 83,
        C6 = 84, D6 = 86, E6 = 88, F6 = 89,
    };

    struct Note
    {
        uint8_t midi; // 0 = rest
        uint8_t len;  // in sixteenths
    };

    // Lead melody, one line per bar (16 sixteenths each).
    static constexpr Note kLead[] = {
        {C6, 3}, {G5, 3}, {E5, 2}, {G5, 2}, {C6, 2}, {D6, 2}, {E6, 2}, // C
        {C6, 3}, {A5, 3}, {E5, 2}, {A5, 2}, {C6, 2}, {B5, 2}, {A5, 2}, // Am
        {A5, 3}, {F5, 3}, {C5, 2}, {F5, 2}, {A5, 2}, {C6, 2}, {A5, 2}, // F
        {G5, 2}, {B5, 2}, {D6, 4}, {C6, 2}, {B5, 2}, {A5, 2}, {B5, 2}, // G
        {C6, 3}, {G5, 3}, {E5, 2}, {G5, 2}, {C6, 2}, {D6, 2}, {E6, 2}, // C
        {E6, 3}, {C6, 3}, {A5, 2}, {C6, 2}, {E6, 2}, {D6, 2}, {C6, 2}, // Am
        {A5, 2}, {C6, 2}, {F6, 4}, {E6, 2}, {D6, 2}, {C6, 2}, {A5, 2}, // F
        {B5, 3}, {D6, 3}, {B5, 2}, {A5, 2}, {G5, 2}, {A5, 2}, {B5, 2}, // G, back to C
    };
    constexpr int kLeadCount = sizeof(kLead) / sizeof(kLead[0]);
    constexpr int leadSteps()
    {
        int s = 0;
        for (const Note &n : kLead)
            s += n.len;
        return s;
    }
    static_assert(leadSteps() == STEPS, "the lead must fill the loop exactly");

    // Bass: per bar a root, played in eighths as root, octave, fifth, octave.
    static constexpr uint8_t kBassRoot[8] = {C3, A2, F2, G2, C3, A2, F2, G2};
    static constexpr uint8_t kBassPattern[8] = {0, 12, 7, 12, 0, 12, 7, 12};

    // Drums per sixteenth: K kick, S snare, h hi-hat. The last bar ends in a snare roll.
    static constexpr char kDrumBar[] = "K.h.S.h.K.hKS.h.";
    static constexpr char kDrumFill[] = "K.h.S.h.K.hKSSSS";
    static_assert(sizeof(kDrumBar) == 17 && sizeof(kDrumFill) == 17, "16 steps per bar");

    // Levels (peak-to-peak for the lead, peak for the others) and lengths in samples.
    constexpr int LEAD_AMP = 11000;
    constexpr int BASS_AMP = 6000;
    constexpr int KICK_AMP = 9000;
    constexpr int SNARE_AMP = 5000;
    constexpr int HAT_AMP = 2200;
    constexpr uint32_t KICK_LEN = 3500;
    constexpr uint32_t SNARE_LEN = 4500;
    constexpr uint32_t HAT_LEN = 1200;
    constexpr uint32_t KICK_INC = incFor(54); // ~185 Hz, then falling

    // 4-bit stepped triangle as the NES makes it: -15..15 in odd steps.
    static inline int tri4(uint32_t phase)
    {
        int s = (int)(phase >> 27); // 0..31
        int v = s < 16 ? 15 - s : s - 16;
        return v * 2 - 15;
    }

    class Tune
    {
    public:
        void reset() { *this = Tune(); }

        // The next sample of each voice.
        void next(int &lead, int &bass, int &drums)
        {
            if (stepPos == 0)
                startStep();
            if (++stepPos == STEP)
            {
                stepPos = 0;
                if (++step == STEPS)
                    step = 0;
            }

            lead = 0;
            if (leadPos < leadSound)
            {
                int a = leadEnv >> 16;
                lead = leadPhase < 0x40000000u ? (a * 3) >> 2 : -(a >> 2); // 25 % duty, no DC
                leadPhase += leadInc;
                leadEnv -= leadEnvStep;
                leadPos++;
            }

            bass = 0;
            if (bassPos < bassSound)
            {
                bass = tri4(bassPhase) * (BASS_AMP / 15);
                bassPhase += bassInc;
                bassPos++;
            }

            drums = 0;
            if (kickPos < KICK_LEN)
            {
                drums += (tri4(kickPhase) * (kickEnv >> 16)) / 15;
                kickPhase += kickInc;
                kickInc -= kickInc >> 12; // pitch falls ~185 -> ~80 Hz
                kickEnv -= kickEnvStep;
                kickPos++;
            }
            if (noisePos < noiseLen)
            {
                if (++noiseTick >= noiseDiv)
                {
                    noiseTick = 0;
                    uint32_t fb = (lfsr ^ (lfsr >> 1)) & 1u;
                    lfsr = (lfsr >> 1) | (fb << 14);
                }
                int a = noiseEnv >> 16;
                drums += (lfsr & 1u) ? a : -a;
                noiseEnv -= noiseEnvStep;
                noisePos++;
            }
        }

        // The mix: one mono sample.
        int16_t nextSample()
        {
            int l, b, d;
            next(l, b, d);
            int s = l + b + d;
            if (s > 32767)
                s = 32767;
            if (s < -32768)
                s = -32768;
            return (int16_t)s;
        }

    private:
        void startStep()
        {
            // Lead: a new note when the previous one has run out.
            if (leadStepsLeft == 0)
            {
                const Note &n = kLead[leadIdx];
                if (++leadIdx == kLeadCount)
                    leadIdx = 0;
                leadStepsLeft = n.len;
                const uint32_t len = n.len * STEP;
                leadSound = n.midi ? len - len / 8 : 0; // a short gap keeps repeated notes apart
                leadPos = 0;
                leadInc = kInc.v[n.midi];
                leadEnv = LEAD_AMP << 16;
                leadEnvStep = leadSound ? (int32_t)(((LEAD_AMP / 2) << 16) / (int32_t)leadSound) : 0; // decays to half
            }
            leadStepsLeft--;

            const int bar = step / 16;
            const int inBar = step % 16;

            // Bass: a new note every eighth, sounding for three quarters of it.
            if ((inBar & 1) == 0)
            {
                bassInc = kInc.v[kBassRoot[bar] + kBassPattern[inBar / 2]];
                bassSound = 2 * STEP * 3 / 4;
                bassPos = 0;
            }

            const char d = (bar == 7 ? kDrumFill : kDrumBar)[inBar];
            if (d == 'K')
            {
                kickPos = 0;
                kickPhase = 0;
                kickInc = KICK_INC;
                kickEnv = KICK_AMP << 16;
                kickEnvStep = (KICK_AMP << 16) / (int32_t)KICK_LEN;
            }
            else if (d == 'S' || d == 'h')
            {
                const bool snare = d == 'S';
                noisePos = 0;
                noiseLen = snare ? SNARE_LEN : HAT_LEN;
                noiseDiv = snare ? 3 : 1; // the snare is clocked slower: darker
                const int a = snare ? SNARE_AMP : HAT_AMP;
                noiseEnv = a << 16;
                noiseEnvStep = (a << 16) / (int32_t)noiseLen;
            }
        }

        uint32_t stepPos = 0; // sample within the current sixteenth
        int step = 0;         // sixteenth within the loop
        // lead
        int leadIdx = 0;
        int leadStepsLeft = 0;
        uint32_t leadSound = 0, leadPos = 0, leadPhase = 0, leadInc = 0;
        int32_t leadEnv = 0, leadEnvStep = 0;
        // bass
        uint32_t bassSound = 0, bassPos = 0, bassPhase = 0, bassInc = 0;
        // kick
        uint32_t kickPos = KICK_LEN, kickPhase = 0, kickInc = 0;
        int32_t kickEnv = 0, kickEnvStep = 0;
        // snare / hi-hat
        uint32_t noisePos = 0, noiseLen = 0, noiseTick = 0, noiseDiv = 1;
        uint32_t lfsr = 1;
        int32_t noiseEnv = 0, noiseEnvStep = 0;
    };
}

#endif // __VOLUMETUNE_GEN_H__
