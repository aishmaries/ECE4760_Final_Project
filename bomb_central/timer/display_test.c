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

volatile bool pressed = false;

// triggered by button press
void gpio_callback(uint gpio, uint32_t event_mask) {
    pressed = true;
}

void timer(void) {
    uint64_t t0 = 0;
    bool running = false;

    while (true) {
        // Start on a press if idle or finished; ignore presses while counting
        if (pressed) {
            pressed = false;
            if (!running) {
                running = true;                  // idle: start counting
                t0 = time_us_64();
            } else if ((time_us_64() - t0) / 1000000u >= START_SECONDS) {
                running = false;                 // finished: reset display to start value
            }
        }

        uint64_t elapsed_us = running ? time_us_64() - t0 : 0;
        uint32_t elapsed_s  = (uint32_t)(elapsed_us / 1000000u);
        uint32_t remaining  = elapsed_s >= START_SECONDS ? 0 : START_SECONDS - elapsed_s;

        uint32_t mins = remaining / 60;
        uint32_t secs = remaining % 60;
        if (mins > 99) mins = 99;

        uint8_t digits[NUM_DIGITS] = {
            (uint8_t)(mins / 10), (uint8_t)(mins % 10),
            (uint8_t)(secs / 10), (uint8_t)(secs % 10)
        };

        // At zero, blink 00.00 twice a second
        bool visible = remaining > 0 || ((elapsed_us / 500000u) % 2 == 0);
        // add some kind of visual/auditory signal for 10 seconds left

        for (uint d = 0; d < NUM_DIGITS; d++) {
            if (visible) {
                uint8_t pattern = FONT[digits[d]];
                if (d == 1) pattern |= DP_BIT;   // dot between minutes and seconds
                gpio_put_masked(SEG_MASK, (uint32_t)pattern << SEG_BASE);
                gpio_put(DIG_BASE + d, 1);       // transistor on
                if (remaining == 0 && visible) { // blinks with the timer when display shows 00.00
                    gpio_put(16, !gpio_get(16));
                    // add more leds as necessary
                    // can probably put the sound stuff here too? maybe irq
                }
            }
            sleep_us(DIGIT_ON_US);
            gpio_put(DIG_BASE + d, 0);           // off before changing segments
        }
    }
}

int main(void) {
    gpio_init_mask(SEG_MASK | DIG_MASK);            // all start low
    gpio_set_dir_out_masked(SEG_MASK | DIG_MASK);

    gpio_init(20);
    gpio_set_dir(20, GPIO_IN);
    gpio_pull_up(20);

    gpio_init(16);
    gpio_set_dir(16, GPIO_OUT);
    gpio_put(16, 0); // begin off
   
    gpio_set_irq_enabled_with_callback(20, GPIO_IRQ_EDGE_FALL, true, &gpio_callback);
    
    timer();
}
