#pragma once

#include "gamepad.h"

namespace io {
#if FRENS_GPIO_GAMEPAD
namespace gpio_pad_detail {
using B = GamePadState::Button;
struct Binding { unsigned pin; uint32_t bit; };
inline constexpr Binding pins[] = {
    {FRENS_PAD_UP, B::UP}, {FRENS_PAD_DOWN, B::DOWN},
    {FRENS_PAD_LEFT, uint32_t(B::LEFT)}, {FRENS_PAD_RIGHT, B::RIGHT},
    {FRENS_PAD_A, B::A}, {FRENS_PAD_B, B::B},
    {FRENS_PAD_SELECT, B::SELECT}, {FRENS_PAD_START, B::START},
};
}

constexpr uint32_t decodeGpioGamePad(uint32_t levels) {
    uint32_t buttons = 0;
    for (auto binding : gpio_pad_detail::pins)
        if ((levels & (uint32_t{1} << binding.pin)) == 0)
            buttons |= binding.bit;
    return buttons;
}

void initGpioGamePad();
uint32_t readGpioGamePad();
#else
inline void initGpioGamePad() {}
inline uint32_t readGpioGamePad() { return 0; }
#endif
}
