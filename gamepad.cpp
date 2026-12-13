/*
 * author : Shuichi TAKANO
 * since  : Sun Jan 02 2022 18:19:28
 */

#include "gpio_gamepad.h"
#if FRENS_GPIO_GAMEPAD
#include "hardware/gpio.h"

void io::initGpioGamePad() {
    for (auto binding : gpio_pad_detail::pins) {
        gpio_init(binding.pin);
        gpio_set_dir(binding.pin, GPIO_IN);
        gpio_pull_up(binding.pin);
    }
}

uint32_t io::readGpioGamePad() {
    return decodeGpioGamePad(gpio_get_all());
}
#endif

#include <stdio.h>

namespace io
{
    namespace
    {
        GamePadState currentGamePad_[2];
        KeyboardState currentKeyboard_ = {};
        MouseState currentMouse_;
    }

    GamePadState &getCurrentGamePadState(int i)
    {
        return currentGamePad_[i];
    }

    const KeyboardState &getCurrentKeyboardState()
    {
        return currentKeyboard_;
    }

    MouseState &getCurrentMouseState()
    {
        return currentMouse_;
    }

    void
    GamePadState::convertButtonsFromAxis(int axisX, int axisY)
    {
        int x = axis[axisX];
        int y = axis[axisY];

        if (x < 64)
        {
            buttons |= Button::LEFT;
        }
        else if (x > 192)
        {
            buttons |= Button::RIGHT;
        }

        if (y < 64)
        {
            buttons |= Button::UP;
        }
        else if (y > 192)
        {
            buttons |= Button::DOWN;
        }
    }

    void
    GamePadState::convertButtonsFromHat()
    {
        static constexpr int table[] = {
            Button::UP,
            Button::UP | Button::RIGHT,
            Button::RIGHT,
            Button::DOWN | Button::RIGHT,
            Button::DOWN,
            Button::LEFT | Button::DOWN,
            Button::LEFT,
            Button::LEFT | Button::UP,
        };
        auto i = static_cast<int>(hat);
        if (i < 8)
        {
            buttons |= table[i];
        }
    }
}