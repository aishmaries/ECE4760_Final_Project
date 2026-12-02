
#include <stdint.h>
#include "pico/stdlib.h"

// ---- Set the countdown start here (seconds, max 5999 = 99:59) ----
#define START_SECONDS 10

// Segments A, B, C, D, E, F, G, DP are on GP2..GP9
#define SEG_BASE 2
#define SEG_MASK (0xFFu << SEG_BASE)

// Digits 1..4 (left to right) are on GP10..GP13
#define DIG_BASE   10
#define NUM_DIGITS 4
#define DIG_MASK   (0x0Fu << DIG_BASE)

#define DIGIT_ON_US 2000
#define DP_BIT      0x80

// Bit 0 = A ... bit 6 = G, bit 7 = DP
static const uint8_t FONT[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66,
    0x6D, 0x7D, 0x07, 0x7F, 0x6F
};

volatile bool boot = true;
volatile bool pressed = false;
volatile int strikes = 0; // when strikes reaches 3 the bomb explodes and display freezes/blinks at the current time

// triggered by button press (reset/start timer)
void gpio_callback(uint gpio, uint32_t event_mask) {
    if (boot) {
        boot = false;
    } else if (gpio == 20) {
        pressed = true;
    } else if (gpio == 27 && !pressed) {
        if (strikes < 3) {
            strikes += 1;
        }
    }
}


void timer(void) {
    uint64_t t0 = 0;
    bool running = false;
    bool exploded = false;
    uint64_t freeze_us = 0;   // elapsed time at the moment of the third strike
    uint64_t boom_t0 = 0;     // when the explosion blinking started

    while (true) {
        // Third strike: stop the clock and remember the time it showed
        if (strikes >= 3 && !exploded) {
            exploded = true;
            freeze_us = running ? time_us_64() - t0 : 0;
            boom_t0 = time_us_64();
        }
        // Press after the explosion: clear the bomb and show the start value again
        if (pressed && exploded) {
            pressed = false;
            exploded = false;
            running = false;
            strikes = 0;
            gpio_put(19, 0);
            gpio_put(18, 0);
            gpio_put(16, 0);
        }

        // Start on a press if idle or finished; ignore presses while counting or exploded
        if (pressed && !exploded) {
            pressed = false;
            if (!running) {
                running = true;                  // idle: start counting
                t0 = time_us_64();
            } else if ((time_us_64() - t0) / 1000000u >= START_SECONDS) {
                running = false;                 // finished: reset display to start value
            }
        }

        uint64_t elapsed_us = exploded ? freeze_us : (running ? time_us_64() - t0 : 0);
        uint32_t elapsed_s  = (uint32_t)(elapsed_us / 1000000u);
        uint32_t remaining  = elapsed_s >= START_SECONDS ? 0 : START_SECONDS - elapsed_s;

        uint32_t mins = remaining / 60;
        uint32_t secs = remaining % 60;
        if (mins > 99) mins = 99;

        uint8_t digits[NUM_DIGITS] = {
            (uint8_t)(mins / 10), (uint8_t)(mins % 10),
            (uint8_t)(secs / 10), (uint8_t)(secs % 10)
        };

        bool visible;
        if (exploded) {
            // Frozen time blinks twice a second
            visible = ((time_us_64() - boom_t0) / 500000u) % 2 == 0;
            // All three strike LEDs blink together with the display
            gpio_put(19, visible);
            gpio_put(18, visible);
            gpio_put(16, visible);
        } else {
            // At zero, blink 00.00 twice a second
            visible = remaining > 0 || ((elapsed_us / 500000u) % 2 == 0);
            // LEDs blink with the display when time runs out
            bool blinking = exploded || remaining == 0;
            int s = strikes;
            gpio_put(19, blinking ? visible : s >= 1);
            gpio_put(18, blinking ? visible : s >= 2);
            gpio_put(16, blinking ? visible : s >= 3);
        }

        for (uint d = 0; d < NUM_DIGITS; d++) {
            if (visible) {
                uint8_t pattern = FONT[digits[d]];
                if (d == 1) pattern |= DP_BIT;   // dot between minutes and seconds
                gpio_put_masked(SEG_MASK, (uint32_t)pattern << SEG_BASE);
                gpio_put(DIG_BASE + d, 1);       // transistor on
            }
            sleep_us(DIGIT_ON_US);
            gpio_put(DIG_BASE + d, 0);           // off before changing segments
        }
    }
}

int main(void) {
    gpio_init_mask(SEG_MASK | DIG_MASK);            // all start low
    gpio_set_dir_out_masked(SEG_MASK | DIG_MASK);

    gpio_init(20); // timer reset/start button
    gpio_set_dir(20, GPIO_IN);
    gpio_pull_up(20);

    gpio_init(27); // strikes button
    gpio_set_dir(27, GPIO_IN);
    gpio_pull_up(27);

    gpio_init(19); // first strike
    gpio_init(18); // second strike
    gpio_init(16); // third strike - bomb explodes (starts blinking at whatever time)
    gpio_set_dir(19, GPIO_OUT);
    gpio_set_dir(18, GPIO_OUT);
    gpio_set_dir(16, GPIO_OUT);
    gpio_put(19, 0); // begin off
    gpio_put(18, 0);
    gpio_put(16, 0);

    gpio_set_irq_enabled_with_callback(20, GPIO_IRQ_EDGE_FALL, true, &gpio_callback);
    gpio_set_irq_enabled_with_callback(27, GPIO_IRQ_EDGE_FALL, true, &gpio_callback);
    timer();
}
