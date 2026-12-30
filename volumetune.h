#ifndef __VOLUMETUNE_H__
#define __VOLUMETUNE_H__
// volumetune - the tune the settings menu plays while the Volume line is selected, so the
// level can be heard while it is changed. An original 8-bit style loop, synthesised from note
// lists in flash with integer code only (also on the RP2040); see volumetune_gen.h.
//
// It goes only to the output the Volume setting controls (FRENS_VOLUME_CONTROL): the TLV320
// DAC, or else the PWM output. HDMI does not get it, whatever External Audio is set to.
// Without such an output, pump() does nothing.
#include <stdint.h>

namespace volumetune
{
    // true: play, from the first note when it was not playing. false: stop.
    void select(bool on);
    void stop();
    bool active();
    // Once per menu frame (Menu_LoadFrame): tops up the output's buffer while playing.
    void pump();
    // The next mono sample at 44100 Hz. Public so the generator is built in every
    // configuration, also where nothing plays it.
    int16_t nextSample();
}

#endif // __VOLUMETUNE_H__
