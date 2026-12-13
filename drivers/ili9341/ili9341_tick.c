// 60.000 Hz frame tick. See ili9341_tick.h.
#include "ili9341_tick.h"
#include "pico/stdlib.h"
#include "hardware/irq.h"
#include "hardware/structs/timer.h"

#define TICK_ALARM 0

static lcd_tick_cb_t tick_cb;
static uint32_t vblank_len;
static uint32_t tick_at;       // time of the current tick
static uint32_t tick_phase;    // 0, 1, 2: which of 16667, 16667, 16666 comes next
static volatile uint32_t ticks;
static bool in_vblank;

static __force_inline void alarm_at(uint32_t t)
{
    timer1_hw->alarm[TICK_ALARM] = t;
    if ((int32_t)(t - timer1_hw->timerawl) <= 0)
        hw_set_bits(&timer1_hw->intf, 1u << TICK_ALARM);
}

static void __not_in_flash_func(tick_irq)(void)
{
    if (!(timer1_hw->ints & (1u << TICK_ALARM)))
        return;
    timer1_hw->armed = 1u << TICK_ALARM;
    hw_clear_bits(&timer1_hw->intf, 1u << TICK_ALARM);
    timer1_hw->intr = 1u << TICK_ALARM;
    if (!in_vblank)
    {
        in_vblank = true;
        ticks++;
        alarm_at(tick_at + vblank_len);
        if (tick_cb)
            tick_cb(true);
    }
    else
    {
        in_vblank = false;
        tick_at += tick_phase == 2 ? 16666u : 16667u;
        tick_phase = tick_phase == 2 ? 0 : tick_phase + 1;
        alarm_at(tick_at);
        if (tick_cb)
            tick_cb(false);
    }
}

void lcd_tick_start(lcd_tick_cb_t cb, uint32_t vblank_us)
{
    tick_cb = cb;
    vblank_len = vblank_us ? vblank_us : 1;
    in_vblank = false;
    tick_phase = 0;
    // Quiet the alarm first: a restart (hstx_restart_core1) may find it armed or pending from
    // the previous run, and the handler must not see that before tick_at is set.
    irq_set_enabled(TIMER1_IRQ_0, false);
    timer1_hw->armed = 1u << TICK_ALARM;
    hw_clear_bits(&timer1_hw->intf, 1u << TICK_ALARM);
    timer1_hw->intr = 1u << TICK_ALARM;
    irq_clear(TIMER1_IRQ_0);
    irq_set_exclusive_handler(TIMER1_IRQ_0, tick_irq);
    irq_set_priority(TIMER1_IRQ_0, PICO_HIGHEST_IRQ_PRIORITY);
    tick_at = timer1_hw->timerawl + 1000;
    timer1_hw->alarm[TICK_ALARM] = tick_at;
    hw_set_bits(&timer1_hw->inte, 1u << TICK_ALARM);
    irq_set_enabled(TIMER1_IRQ_0, true);
}

void lcd_tick_stop(void)
{
    irq_set_enabled(TIMER1_IRQ_0, false);
    hw_clear_bits(&timer1_hw->inte, 1u << TICK_ALARM);
    timer1_hw->armed = 1u << TICK_ALARM;
    hw_clear_bits(&timer1_hw->intf, 1u << TICK_ALARM);
    timer1_hw->intr = 1u << TICK_ALARM;
    irq_remove_handler(TIMER1_IRQ_0, tick_irq);
}

uint32_t lcd_tick_count(void)
{
    return ticks;
}
