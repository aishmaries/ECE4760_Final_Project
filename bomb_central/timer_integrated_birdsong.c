
#include <stdint.h>
#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "pico/multicore.h"
#include "countdown.h"
#include "explosion.h"
#include "buzzer.h"
// #include "northern_cardinal.h"
// #include "blue_jay.h"
// #include "montezuma.h"
// #include "goldfinch.h"
// #include "yay.h"

// 0 - cardinal
// 1 - goldfinch
// 2 - bluejay
// 3 - montezuma
#define BIRD 3

// ---- Set the countdown start here (seconds, max 5999 = 99:59) ----
#define START_SECONDS 50

// Segments A, B, C, D, E, F, G, DP are on GP2..GP9
#define SEG_BASE 2
#define SEG_MASK (0xFFu << SEG_BASE)

// Digits 1..4 (left to right) are on GP10..GP13
#define DIG_BASE   10
#define NUM_DIGITS 4
#define DIG_MASK   (0x0Fu << DIG_BASE)

#define DIGIT_ON_US 2000
#define DP_BIT      0x80

// SPI for speaker
#define PIN_CS        17
#define PIN_SCK       18
#define PIN_MOSI      19
#define DAC_SPI       spi0
#define DAC_MID       2048

static uint64_t start_us;
static uint64_t sample_count;

// Bit 0 = A ... bit 6 = G, bit 7 = DP
static const uint8_t FONT[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66,
    0x6D, 0x7D, 0x07, 0x7F, 0x6F
};

volatile bool boot = true;
volatile bool pressed = false;
volatile int strikes = 0; // when strikes reaches 3 the bomb explodes and display freezes/blinks at the current time
volatile int bird_song = 0; // choose bird song
volatile bool won = false;  // set by the win button (gpio 28); handled in timer()

// Sound requests: set by the button callback (core 0), played by core 1
#define SOUND_NONE      0
#define SOUND_BUZZER    1
#define SOUND_EXPLOSION 2
volatile int sound_req = SOUND_NONE;
volatile bool bird_on = false;   // true while the birdsong should loop in the background

// SPEAKER FUNCTIONS
static inline void dac_write(uint16_t value) {
    uint16_t cmd = 0x3000 | (value & 0x0FFF);   // channel A, 1x gain, active
    gpio_put(PIN_CS, 0);
    spi_write16_blocking(DAC_SPI, &cmd, 1);
    gpio_put(PIN_CS, 1);
}

static inline void wait_next_sample(uint32_t rate) {
    sample_count++;
    uint64_t target = start_us + (sample_count * 1000000ULL) / rate;
    while (time_us_64() < target) {
        tight_loop_contents();
    }
}

static void play_clip(const uint8_t *data, uint32_t len, uint32_t rate) {
    start_us = time_us_64();
    sample_count = 0;
    for (uint32_t i = 0; i < len; i++) {
        dac_write((uint16_t)data[i] << 4);   // 8-bit -> 12-bit (128 -> 2048 midpoint)
        wait_next_sample(rate);
    }
    dac_write(DAC_MID);                      // rest at midpoint between plays
}


typedef struct {
    const uint8_t *data;   // NULL = voice is idle
    uint32_t len;
    uint32_t pos;
} voice_t;

#define SOUND_COUNTDOWN 3
#define SOUND_STOP_MUSIC 4
#define SOUND_YAY 5

static void core1_audio(void) {
    voice_t music = {0}, sfx = {0};
    uint32_t bird_pos = 0;
    start_us = time_us_64();
    sample_count = 0;

    while (true) {
        // Pick up a new request from core 0
        int req = sound_req;
        if (req != SOUND_NONE) {
            sound_req = SOUND_NONE;
            if (req == SOUND_BUZZER)     sfx   = (voice_t){buzzer,    BUZZER_LEN,    0};
            if (req == SOUND_EXPLOSION) {
                sfx = (voice_t){explosion, EXPLOSION_LEN, 0};
                music.data = NULL;          // the bomb going off ends the music
            }
            if (req == SOUND_COUNTDOWN)  music = (voice_t){countdown, COUNTDOWN_LEN, 0};
            if (req == SOUND_STOP_MUSIC) music.data = NULL;
            if (req == SOUND_YAY) {
                sfx = (voice_t){yay, YAY_LEN, 0};
                music.data = NULL;          // winning ends the countdown music
            }
        }

        int32_t mix = 0;
        if (music.data) {
            mix += ((int32_t)music.data[music.pos] - 128) / 2;   // music at half volume
            if (++music.pos >= music.len) music.data = NULL;
        }
        if (sfx.data) {
            mix += (int32_t)sfx.data[sfx.pos] - 128;            // effects at full volume
            if (++sfx.pos >= sfx.len) sfx.data = NULL;
        }
        // Bird loop: plays only when nothing else is, so the countdown and buzzer take priority
        if (bird_on && !music.data && !sfx.data) {
            switch (BIRD) {
            case 0:
                mix += (int32_t)northern_cardinal[bird_pos] - 128;
                if (++bird_pos >= NORTHERN_CARDINAL_LEN) bird_pos = 0;
                break;
            case 1:
                mix += (int32_t)goldfinch[bird_pos] - 128;
                if (++bird_pos >= GOLDFINCH_LEN) bird_pos = 0;
                break;
            case 2:
                mix += (int32_t)blue_jay[bird_pos] - 128;
                if (++bird_pos >= BLUE_JAY_LEN) bird_pos = 0;
                break;
            case 3:
                mix += (int32_t)montezuma[bird_pos] - 128;
                if (++bird_pos >= MONTEZUMA_LEN) bird_pos = 0;
                break;
            }
        } else if (!bird_on) {
            bird_pos = 0;                                            // restart from the top next time
        }

        if (mix >  127) mix =  127;
        if (mix < -128) mix = -128;
        dac_write((uint16_t)(mix + 128) << 4);
        wait_next_sample(22050);
    }
}

// triggered by button press (reset/start timer)
// Keep this short: it interrupts the display loop, so it only sets flags.
void gpio_callback(uint gpio, uint32_t event_mask) {

    if (boot) {
        boot = false;
    } else if (gpio == 20) { // start/reset
        pressed = true;
    } else if (gpio == 27 && !pressed && !won) { // strikes (ignored once the game is won)
        if (strikes < 3) {
            strikes += 1;
            if (strikes < 3) sound_req = SOUND_BUZZER;   // strike 3's explosion is requested in timer()
        }
    } else if (gpio == 22 && !pressed && !won) { // finished morse code module
        bird_on = true;
    } else if (gpio == 21 && !pressed && !won) { // finished button module
        bird_on = false;
    } else if (gpio == 28) { // game win: timer() freezes the system and plays the yay sound
        if (strikes < 3) won = true;                     // can't win a bomb that already exploded
    }
}


void timer(void) {
    uint64_t t0 = 0;
    bool running = false;
    bool exploded = false;
    uint64_t freeze_us = 0;   // elapsed time at the moment of the third strike
    uint64_t boom_t0 = 0;     // when the explosion blinking started
    bool music_started = false;  // countdown music already requested this round
    bool timeout_fired = false;  // time-up explosion already requested this round
    bool won_active = false;     // game won: clock frozen, LEDs held, waiting for reset

    while (true) {
        // Win button: freeze the clock at the current time and play the yay sound.
        // Only counts while a round is running with time left.
        if (won && !won_active) {
            if (running && !exploded && (time_us_64() - t0) / 1000000u < START_SECONDS) {
                won_active = true;
                freeze_us = time_us_64() - t0;
                sound_req = SOUND_YAY;
                bird_on = false;
            } else {
                won = false;                     // not in a winnable state: ignore the press
            }
        }
        // Third strike: stop the clock and remember the time it showed
        if (strikes >= 3 && !exploded) {
            exploded = true;
            freeze_us = running ? time_us_64() - t0 : 0;
            boom_t0 = time_us_64();
            sound_req = SOUND_EXPLOSION;
            bird_on = false;
        }
        // Press after the explosion: clear the bomb and show the start value again
        if (pressed && (exploded || won_active)) {
            pressed = false;
            exploded = false;
            won_active = false;
            won = false;
            running = false;
            strikes = 0;
            sound_req = SOUND_STOP_MUSIC;
        }

        // Start on a press if idle or finished; ignore presses while counting or exploded
        if (pressed && !exploded) {
            pressed = false;
            if (!running) {
                running = true;                  // idle: start counting
                t0 = time_us_64();
                music_started = false;           // new round: allow sounds to fire once again
                timeout_fired = false;
                //bird_on = true;                  // start the bird loop
            } else if ((time_us_64() - t0) / 1000000u >= START_SECONDS) {
                running = false;                 // finished: reset display to start value
                sound_req = SOUND_STOP_MUSIC;
                bird_on = false;
                strikes = 0;
            }
        }

        uint64_t elapsed_us = (exploded || won_active) ? freeze_us : (running ? time_us_64() - t0 : 0);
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
        if (won_active) {
            // Frozen time stays solid (no blinking); the strike LEDs keep whatever state they had
            visible = true;
        } else if (exploded) {
            // Frozen time blinks twice a second
            visible = ((time_us_64() - boom_t0) / 500000u) % 2 == 0;
            // All three strike LEDs blink together with the display
            gpio_put(14, visible);
            gpio_put(15, visible);
            gpio_put(16, visible);
        } else {
            // At zero, blink 00.00 twice a second
            visible = remaining > 0 || ((elapsed_us / 500000u) % 2 == 0);
            // LEDs blink with the display when time runs out
            bool blinking = exploded || remaining == 0;
            int s = strikes;
            gpio_put(14, blinking ? visible : s >= 1);
            gpio_put(15, blinking ? visible : s >= 2);
            gpio_put(16, blinking ? visible : s >= 3);
        }

        // Each sound is requested once, on the loop pass where its condition first becomes true.
        // (Setting sound_req on every pass would restart the clip every ~8 ms.)
        if (running && !exploded && !won_active && remaining <= 30 && remaining > 0 && !music_started) {
            music_started = true;
            sound_req = SOUND_COUNTDOWN;
        }
        if (running && !exploded && remaining == 0 && !timeout_fired) {
            timeout_fired = true;
            sound_req = SOUND_EXPLOSION;
            bird_on = false;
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

    gpio_init(21); // right bird button
    gpio_set_dir(21, GPIO_IN);
    gpio_pull_up(21);

    gpio_init(22); // finished morse code button
    gpio_set_dir(22, GPIO_IN);
    gpio_pull_up(22);

    gpio_init(28); // win game button
    gpio_set_dir(28, GPIO_IN);
    gpio_pull_up(28);

    gpio_init(14); // first strike
    gpio_init(15); // second strike
    gpio_init(16); // third strike - bomb explodes (starts blinking at whatever time)
    gpio_set_dir(14, GPIO_OUT);
    gpio_set_dir(15, GPIO_OUT);
    gpio_set_dir(16, GPIO_OUT);
    gpio_put(14, 0); // begin off
    gpio_put(15, 0);
    gpio_put(16, 0);

    spi_init(DAC_SPI, 10 * 1000 * 1000);
    spi_set_format(DAC_SPI, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);

    gpio_init(PIN_CS);
    gpio_set_dir(PIN_CS, GPIO_OUT);
    gpio_put(PIN_CS, 1);

    dac_write(DAC_MID);

    multicore_launch_core1(core1_audio);   // audio runs on the second core

    gpio_set_irq_enabled_with_callback(20, GPIO_IRQ_EDGE_FALL, true, &gpio_callback); // reset/start
    gpio_set_irq_enabled_with_callback(27, GPIO_IRQ_EDGE_FALL, true, &gpio_callback); // strikes
    gpio_set_irq_enabled_with_callback(21, GPIO_IRQ_EDGE_FALL, true, &gpio_callback); // right bird button
    gpio_set_irq_enabled_with_callback(22, GPIO_IRQ_EDGE_FALL, true, &gpio_callback); // finished morse code button
    gpio_set_irq_enabled_with_callback(28, GPIO_IRQ_EDGE_FALL, true, &gpio_callback); // win game
    timer();
}
