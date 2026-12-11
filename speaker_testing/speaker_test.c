// Written by Claude
// speaker_test.c
// Plays the bomb's sound effects on a speaker driven by GP17.
// Hardware: GP17 -> 1 kOhm -> NPN base; speaker + 47 Ohm + flyback diode on the
// collector side, powered from the bench supply (5 V), supply (-) tied to Pico GND.
// (Later, the same code works with GP17 going into an amplifier's input.)
//
// The program loops through every sound once, then pauses 3 s and repeats:
//   1. test scale       - checks the speaker works at different pitches
//   2. countdown ticks  - beeps that speed up, like the bomb timer near zero
//   3. strike buzz      - harsh low buzz for a wrong answer
//   4. module solved    - short rising chirp
//   5. defused          - happy little melody
//   6. explosion        - falling noise burst
//
// How the tone works: PWM toggles the pin at the note's frequency with a 50%
// duty cycle, which makes a square wave. Square waves sound buzzy (old video
// game style); that's fine for a bomb.

#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/pwm.h"

#define SPEAKER_PIN 17

// ---------------------------------------------------------------------------
// Speaker driver
// ---------------------------------------------------------------------------
static uint speaker_slice;

void speaker_init(void) {
    gpio_set_function(SPEAKER_PIN, GPIO_FUNC_PWM);
    speaker_slice = pwm_gpio_to_slice_num(SPEAKER_PIN);
    pwm_set_clkdiv(speaker_slice, 125.0f);   // 125 MHz / 125 = PWM counter ticks at 1 MHz
    pwm_set_gpio_level(SPEAKER_PIN, 0);      // pin held low = transistor off = silent
    pwm_set_enabled(speaker_slice, true);
}

// Start a tone at freq_hz (about 16 Hz to 20 kHz). 0 = silence.
void speaker_tone(uint32_t freq_hz) {
    if (freq_hz < 16) {                      // also handles 0
        pwm_set_gpio_level(SPEAKER_PIN, 0);
        return;
    }
    uint32_t wrap = 1000000 / freq_hz - 1;   // counter steps per period (1 MHz clock)
    pwm_set_wrap(speaker_slice, wrap);
    pwm_set_gpio_level(SPEAKER_PIN, wrap / 2);   // high for half the period
}

void speaker_off(void) {
    speaker_tone(0);
}

// Play a tone for ms milliseconds, then stop (blocking)
void beep(uint32_t freq_hz, uint32_t ms) {
    speaker_tone(freq_hz);
    sleep_ms(ms);
    speaker_off();
}

// Tiny random number generator (xorshift) for the explosion noise
static uint32_t rng_state = 0x12345678;
static uint32_t rand32(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

// ---------------------------------------------------------------------------
// Sound effects
// ---------------------------------------------------------------------------

// Notes (Hz)
#define C5 523
#define D5 587
#define E5 659
#define G5 784
#define A5 880
#define C6 1047

void sfx_test_scale(void) {
    const uint32_t notes[] = {262, 330, 392, 523, 659, 784, 1047, 2093};
    for (int i = 0; i < 8; i++) {
        beep(notes[i], 150);
        sleep_ms(50);
    }
}

// Timer beeps that get faster: the gap shrinks from 900 ms to 60 ms
void sfx_countdown(void) {
    for (int gap = 900; gap > 60; gap = gap * 3 / 4) {
        beep(2000, 60);          // short high "pip"
        sleep_ms(gap);
    }
    beep(2000, 600);             // long final tone
}

// Wrong answer: low harsh buzz, twice
void sfx_strike(void) {
    for (int i = 0; i < 2; i++) {
        beep(110, 250);
        sleep_ms(80);
    }
}

// Module solved: quick sweep upward
void sfx_solved(void) {
    for (uint32_t f = 600; f <= 1800; f += 40) {
        speaker_tone(f);
        sleep_ms(8);
    }
    speaker_off();
}

// Whole bomb defused: little victory tune
void sfx_defused(void) {
    const uint32_t melody[]   = {C5, E5, G5, C6, 0, G5, C6};
    const uint32_t lengths[]  = {120, 120, 120, 250, 60, 120, 450};
    for (int i = 0; i < 7; i++) {
        beep(melody[i], lengths[i]);
        sleep_ms(20);
    }
}

// Explosion: random pitches jumping around, sliding lower and lower
void sfx_explosion(void) {
    for (int step = 0; step < 300; step++) {
        uint32_t top = 2000 - step * 6;          // the noise "band" falls over time
        if (top < 60) top = 60;
        speaker_tone(40 + rand32() % top);       // random pitch below the band's top
        sleep_ms(4);
    }
    speaker_off();
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
int main(void) {
    stdio_init_all();
    speaker_init();
    sleep_ms(500);

    while (true) {
        printf("1. test scale\n");     sfx_test_scale();  sleep_ms(800);
        printf("2. countdown\n");      sfx_countdown();   sleep_ms(800);
        printf("3. strike\n");         sfx_strike();      sleep_ms(800);
        printf("4. module solved\n");  sfx_solved();      sleep_ms(800);
        printf("5. defused\n");        sfx_defused();     sleep_ms(800);
        printf("6. explosion\n");      sfx_explosion();
        printf("(pause)\n");           sleep_ms(3000);
    }
}