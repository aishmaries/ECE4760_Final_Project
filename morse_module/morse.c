// morse.c
// Morse vibration module.
// - 3x4 keypad: rows on GP9-GP12 (through 330 ohm resistors), columns on GP13-GP15
//   Keypad scanning is adapted from V. Hunter Adams' ECE 4760 keypad code.
// - Vibration motor on GP16, switched through an NPN transistor
// - Onboard LED (green) for feedback, until the RGB LED has resistors
//
// How to play:
//   1. Press * : the motor buzzes a digit (0-9) in Morse code
//   2. Press the digit you think it was
//        wrong -> LED blinks 5 times (strike); press * to feel it again
//        right -> LED stays on (module solved)
//   3. Press # after solving to start a new round with a new digit

#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "pico/cyw43_arch.h"   // the onboard LED is wired through the Wi-Fi chip

// ---- Pins ------------------------------------------------------------------
#define BASE_KEYPAD_PIN 9      // GP9-GP12 = rows 1-4, GP13-GP15 = columns 1-3
#define MOTOR_PIN       16

// ---- Morse timing (milliseconds) -------------------------------------------
#define DOT_MS   200
#define DASH_MS  (3 * DOT_MS)  // standard Morse: a dash is 3 dots long
#define GAP_MS   DOT_MS        // pause between dots and dashes inside one digit

// ---- Keypad codes (from Hunter Adams' keypad code) -------------------------
// Index 0-9 = digits 0-9, index 10 = '*', index 11 = '#'
#define KEY_STAR  10
#define KEY_HASH  11
#define NUMKEYS   12
#define KEYROWS   4

static const uint32_t keycodes[NUMKEYS] = {0x28, 0x11, 0x21, 0x41, 0x12,
                                           0x22, 0x42, 0x14, 0x24, 0x44,
                                           0x18, 0x48};
static const uint32_t scancodes[KEYROWS] = {0x01, 0x02, 0x04, 0x08};
static const uint32_t button_mask = 0x70;   // the three column bits

// ---- Morse code for the digits 0-9 -----------------------------------------
static const char *MORSE_DIGITS[10] = {
    "-----",  // 0
    ".----",  // 1
    "..---",  // 2
    "...--",  // 3
    "....-",  // 4
    ".....",  // 5
    "-....",  // 6
    "--...",  // 7
    "---..",  // 8
    "----.",  // 9
};

// ---- Game state ------------------------------------------------------------
typedef enum {
    GAME_WAITING_FOR_STAR,     // round ready, waiting for the player to press *
    GAME_WAITING_FOR_ANSWER,   // code has been played, waiting for a digit
    GAME_SOLVED
} game_state_t;

static game_state_t game_state;
static int target_digit;
static int strikes = 0;

// ---- Onboard LED -----------------------------------------------------------
static void set_led(bool on) {
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

static void blink(int times, int on_ms, int off_ms) {
    for (int i = 0; i < times; i++) {
        set_led(true);  sleep_ms(on_ms);
        set_led(false); sleep_ms(off_ms);
    }
}

// ---- Motor -----------------------------------------------------------------
static void motor_init(void) {
    gpio_init(MOTOR_PIN);
    gpio_set_dir(MOTOR_PIN, GPIO_OUT);
    gpio_put(MOTOR_PIN, 0);
}

static void buzz(int ms) {
    gpio_put(MOTOR_PIN, 1);
    sleep_ms(ms);
    gpio_put(MOTOR_PIN, 0);
}

// Buzz one digit in Morse code (blocks until it's finished)
static void play_morse_digit(int digit) {
    const char *code = MORSE_DIGITS[digit];
    for (int i = 0; code[i] != '\0'; i++) {
        buzz(code[i] == '.' ? DOT_MS : DASH_MS);
        sleep_ms(GAP_MS);
    }
}

// ---- Keypad (adapted from Hunter Adams' keypad code) -----------------------
static void keypad_init(void) {
    gpio_init_mask((0x7F << BASE_KEYPAD_PIN));                            // all 7 keypad pins
    gpio_set_dir_out_masked((0xF << BASE_KEYPAD_PIN));                    // rows are outputs
    gpio_put_masked((0xF << BASE_KEYPAD_PIN), (0x0 << BASE_KEYPAD_PIN));  // rows start low
    gpio_pull_down((BASE_KEYPAD_PIN + 4));                                // columns: pull-downs
    gpio_pull_down((BASE_KEYPAD_PIN + 5));
    gpio_pull_down((BASE_KEYPAD_PIN + 6));
}

// Returns the index of the key held down right now (0-11), or -1 for none
static int scan_keypad(void) {
    uint32_t keypad = 0;
    int i;

    // Drive one row high at a time and see whether any column goes high
    for (i = 0; i < KEYROWS; i++) {
        gpio_put_masked((0xF << BASE_KEYPAD_PIN), (scancodes[i] << BASE_KEYPAD_PIN));
        sleep_us(1);
        keypad = ((gpio_get_all() >> BASE_KEYPAD_PIN) & 0x7F);
        if (keypad & button_mask) break;
    }

    if (keypad & button_mask) {
        for (i = 0; i < NUMKEYS; i++) {
            if (keypad == keycodes[i]) return i;
        }
    }
    return -1;   // no key, or two keys at once
}

// Debounce FSM (same four states as the ECE 4760 lab):
// returns a key index ONCE when a press is confirmed, otherwise -1
typedef enum { NOT_PRESSED, MAYBE_PRESSED, PRESSED, MAYBE_NOT_PRESSED } debounce_state_t;

static int get_key_press(void) {
    static debounce_state_t state = NOT_PRESSED;
    static int possible_key = -1;
    int key = scan_keypad();

    switch (state) {
        case NOT_PRESSED:
            if (key != -1) { possible_key = key; state = MAYBE_PRESSED; }
            break;
        case MAYBE_PRESSED:
            if (key == possible_key) {
                state = PRESSED;
                //blink(3, 200, 200);   // debug: show that a press was detected
                return key;           // confirmed press
            }
            state = NOT_PRESSED;
            break;
        case PRESSED:
            if (key != possible_key) state = MAYBE_NOT_PRESSED;
            break;
        case MAYBE_NOT_PRESSED:
            if (key == possible_key) state = PRESSED;
            else                     state = NOT_PRESSED;
            break;
    }
    return -1;
}

// ---- Game ------------------------------------------------------------------
static void new_round(void) {
    target_digit = get_rand_32() % 10;
    game_state = GAME_WAITING_FOR_STAR;
    set_led(false);
    printf("New round: target digit is %d (%s)\n", target_digit, MORSE_DIGITS[target_digit]);
}

static void handle_key(int key) {
    switch (game_state) {
        case GAME_WAITING_FOR_STAR:
        case GAME_WAITING_FOR_ANSWER:
            if (key == KEY_STAR) {
                printf("Playing Morse code\n");
                play_morse_digit(target_digit);
                game_state = GAME_WAITING_FOR_ANSWER;
            } else if (key <= 9 && game_state == GAME_WAITING_FOR_ANSWER) {
                if (key == target_digit) {
                    game_state = GAME_SOLVED;
                    set_led(true);                   // solved: LED stays on
                    printf("Pressed %d: CORRECT, module solved\n", key);
                } else {
                    strikes++;
                    printf("Pressed %d: WRONG, strike %d\n", key, strikes);
                    blink(5, 80, 80);                // strike: 5 fast blinks
                }
            }
            break;

        case GAME_SOLVED:
            if (key == KEY_HASH) new_round();        // # after solving = play again
            break;
    }
}

// ---- Main ------------------------------------------------------------------
int main(void) {
    stdio_init_all();

    if (cyw43_arch_init()) {
        printf("Wi-Fi chip failed to start\n");
        return 1;
    }

    keypad_init();
    motor_init();

    blink(3, 200, 200);   // startup: program is running
    new_round();

    while (true) {
        int key = get_key_press();
        if (key != -1) handle_key(key);
        sleep_ms(30);     // scan about 30 times per second
    }
}