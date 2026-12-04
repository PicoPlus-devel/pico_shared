// Support for Wii Classic Controller and similar devices over I2C

#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
#include "stdio.h"
#include "pico/stdlib.h"
#include "hardware/i2c.h"
#include "wiipad.h"
#include "i2c_xfer_guard.h"
static bool wiipad_connected = false;

// One transfer with the USB console's interrupt held off (see i2c_xfer_guard.h).
static int wii_write(const uint8_t *src, size_t len, uint timeout_us) {
    bool g = i2c_xfer_guard_begin();
    int r = i2c_write_timeout_us(WII_I2C, WII_ADDR, src, len, false, timeout_us);
    i2c_xfer_guard_end(g);
    return r;
}

static int wii_read(uint8_t *dst, size_t len, uint timeout_us) {
    bool g = i2c_xfer_guard_begin();
    int r = i2c_read_timeout_us(WII_I2C, WII_ADDR, dst, len, false, timeout_us);
    i2c_xfer_guard_end(g);
    return r;
}
#if FRENS_ATTRACT_APP
// What wiipad_read() returned last: attract mode's input watch (FrensHelpers.cpp)
// reads it instead of polling the pad itself.
static uint16_t wiipad_last = 0;
uint16_t wiipad_last_read(void) {
    return wiipad_last;
}
#endif

bool wiipad_is_connected() {
    return wiipad_connected;
}

void wiipad_begin(void) {
    if (wiipad_connected) {
        return; // already initialized
    }
    i2c_init(WII_I2C, 400000);
    gpio_set_function(WII_PIN_SDA, GPIO_FUNC_I2C);
    gpio_set_function(WII_PIN_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(WII_PIN_SDA);
    gpio_pull_up(WII_PIN_SCL);
    uint8_t init1[] = { 0xF0, 0x55 };
    uint8_t init2[] = { 0xFB, 0x00 };
    if ( wii_write(init1, 2, 300) == 2) {
        sleep_ms(100);
        printf("Wii Pad first init step successful\n");
        if ( wii_write(init2, 2, 300) == 2) {
            sleep_ms(100);
            wiipad_connected = true;
            printf("Wii Pad initialized successfully\n");
            return;
        }
    }
    wiipad_connected = false;
    //printf("Wii Pad init failed, no controller found\n");
}

uint16_t wiipad_read(void) {
    static constexpr int LEFT = 1 << 6;
    static constexpr int RIGHT = 1 << 7;
    static constexpr int UP = 1 << 4;
    static constexpr int DOWN = 1 << 5;
    static constexpr int SELECT = 1 << 2;
    static constexpr int START = 1 << 3;
    static constexpr int A = 1 << 0;
    static constexpr int B = 1 << 1;
    static constexpr int X = 1 << 8;
    static constexpr int Y = 1 << 9;
    static constexpr int L = 1 << 10;
    static constexpr int R = 1 << 11;

    if ( !wiipad_connected ) {
        return 0;
    }
    uint16_t v = 0;
    uint8_t req[] = { 0x00 };
    uint8_t buf[6];
    wii_write(req, 1, 100);
    sleep_us(200);
    if (wii_read(buf, sizeof buf, 600) == sizeof buf) {
        if (!(buf[5] & 0x01)) v |= UP;
        if (!(buf[4] & 0x40)) v |= DOWN;
        if (!(buf[5] & 0x02)) v |= LEFT;
        if (!(buf[4] & 0x80)) v |= RIGHT;
        if (!(buf[5] & 0x10)) v |= A;
        if (!(buf[5] & 0x40)) v |= B;
        if (!(buf[5] & 0x08)) v |= X;
        if (!(buf[5] & 0x20)) v |= Y;
        if (!(buf[4] & 0x10)) v |= SELECT;
        if (!(buf[4] & 0x04)) v |= START;
        // Shoulders: LT/RT full-press bits (how the NES/SNES-Classic-mini
        // pads report L/R) unioned with ZL/ZR (Classic Controller Pro).
        if (!(buf[4] & 0x20) || !(buf[5] & 0x80)) v |= L;
        if (!(buf[4] & 0x02) || !(buf[5] & 0x04)) v |= R;
    }
#if FRENS_ATTRACT_APP
    wiipad_last = v;
#endif
    return v;
}

void wiipad_end(void) {
    i2c_deinit(WII_I2C);
    gpio_set_pulls(WII_PIN_SDA, 0, 0);
    gpio_set_pulls(WII_PIN_SCL, 0, 0);
    gpio_set_function(WII_PIN_SDA, GPIO_FUNC_NULL);
    gpio_set_function(WII_PIN_SCL, GPIO_FUNC_NULL);
}

#endif // end WII_PIN_SDA + WII_PIN_SCL
