// wires.c
// Wires module, Step 2: the puzzle logic.
// - 6 wires on GP2-GP7, each wired from the GPIO to GND (internal pull-ups on)
// - Follows the "6 wires" rules from the Keep Talking and Nobody Explodes manual
// - Uses the Pico W's onboard (green) LED for now:
//     3 blinks at startup      = program running
//     off                      = module armed, waiting for a wire to be pulled
//     fast blinking (strike)   = wrong wire pulled
//     solid on                 = correct wire pulled, module solved
// To play again after solving, plug the correct wire back in: the module re-arms.

#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"   // the onboard LED is wired through the Wi-Fi chip

// ---- Hardware --------------------------------------------------------------
#define NUM_WIRES      6
#define DEBOUNCE_COUNT 3      // a change must be seen 3 reads in a row (3 x 20 ms)

// Wire 1 is at index 0 (top of the module)
static const uint WIRE_PINS[NUM_WIRES] = {2, 3, 4, 5, 6, 7};

// ---- Puzzle configuration --------------------------------------------------
typedef enum { RED, WHITE, YELLOW, BLUE, BLACK } wire_color_t;

// The colors physically plugged into GP2..GP7, top to bottom
static const wire_color_t WIRE_COLORS[NUM_WIRES] = {RED, WHITE, YELLOW, BLUE, WHITE, BLACK};

// Last digit of the bomb's serial number. Placeholder for now:
// later the central Pico will send the real serial number.
#define SERIAL_LAST_DIGIT 4

// ---- Module state machine --------------------------------------------------
typedef enum {
    MODULE_WAITING_FOR_WIRES,   // not all wires plugged in yet
    MODULE_ARMED,               // all wires in, waiting for the player to pull one
    MODULE_SOLVED               // correct wire pulled
} module_state_t;

static module_state_t state = MODULE_WAITING_FOR_WIRES;
static int correct_wire;      // index of the wire to pull (0-5)
static int strikes = 0;

// ---- Wire reading state ----------------------------------------------------
static bool    connected[NUM_WIRES];      // debounced state of each wire
static uint8_t change_count[NUM_WIRES];   // reads in a row that disagree with it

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

// ---- Puzzle rules (manual: "6 wires") --------------------------------------
static int count_color(wire_color_t color) {
    int count = 0;
    for (int i = 0; i < NUM_WIRES; i++) {
        if (WIRE_COLORS[i] == color) count++;
    }
    return count;
}

// Returns the index (0-5) of the wire that must be pulled
static int solve_six_wires(int serial_last_digit) {
    bool serial_odd = (serial_last_digit % 2) == 1;
    int yellow = count_color(YELLOW);
    int white  = count_color(WHITE);
    int red    = count_color(RED);

    if (yellow == 0 && serial_odd) return 2;   // no yellow + odd serial -> third wire
    if (yellow == 1 && white > 1)  return 3;   // one yellow + more than one white -> fourth wire
    if (red == 0)                  return 5;   // no red -> last wire
    return 3;                                  // otherwise -> fourth wire
}

// ---- Wires -----------------------------------------------------------------
// Raw read: the pin is pulled up, so LOW means the wire connects it to ground
static bool wire_is_connected_raw(int i) {
    return !gpio_get(WIRE_PINS[i]);
}

static void wires_init(void) {
    for (int i = 0; i < NUM_WIRES; i++) {
        gpio_init(WIRE_PINS[i]);
        gpio_set_dir(WIRE_PINS[i], GPIO_IN);
        gpio_pull_up(WIRE_PINS[i]);
    }
    sleep_ms(10);   // let the pull-ups settle
    for (int i = 0; i < NUM_WIRES; i++) {
        connected[i] = wire_is_connected_raw(i);
        change_count[i] = 0;
    }
}

static bool all_wires_connected(void) {
    for (int i = 0; i < NUM_WIRES; i++) {
        if (!connected[i]) return false;
    }
    return true;
}

// ---- Game reactions --------------------------------------------------------
static void on_wire_removed(int i) {
    if (state != MODULE_ARMED) return;   // only pulls while armed count

    if (i == correct_wire) {
        state = MODULE_SOLVED;
        set_led(true);                   // solved: LED stays on
        printf("Wire %d pulled: CORRECT, module solved\n", i + 1);
    } else {
        strikes++;
        printf("Wire %d pulled: WRONG, strike %d\n", i + 1, strikes);
        blink(5, 80, 80);                // strike: fast blinks, then back off
    }
}

static void on_wire_connected(int i) {
    printf("Wire %d connected\n", i + 1);
    // Plugging everything back in re-arms the module (handy for testing)
    if (state != MODULE_ARMED && all_wires_connected()) {
        state = MODULE_ARMED;
        set_led(false);
        printf("All wires in: module armed\n");
    }
}

// ---- Main ------------------------------------------------------------------
int main(void) {
    stdio_init_all();

    // Start the Wi-Fi chip (only needed here to control the onboard LED)
    if (cyw43_arch_init()) {
        printf("Wi-Fi chip failed to start\n");
        return 1;
    }

    blink(3, 200, 200);   // startup: program is running
    wires_init();

    correct_wire = solve_six_wires(SERIAL_LAST_DIGIT);
    printf("Correct wire this round: %d\n", correct_wire + 1);

    if (all_wires_connected()) {
        state = MODULE_ARMED;
        printf("All wires in: module armed\n");
    } else {
        state = MODULE_WAITING_FOR_WIRES;
        printf("Plug in all wires to arm the module\n");
    }
    set_led(false);

    while (true) {
        for (int i = 0; i < NUM_WIRES; i++) {
            bool raw = wire_is_connected_raw(i);

            if (raw != connected[i]) {
                // Pin disagrees with the saved state: accept it only if it stays that way
                change_count[i]++;
                if (change_count[i] >= DEBOUNCE_COUNT) {
                    connected[i] = raw;
                    change_count[i] = 0;
                    if (raw) on_wire_connected(i);
                    else     on_wire_removed(i);
                }
            } else {
                change_count[i] = 0;   // back to normal, so it was just a bounce
            }
        }
        sleep_ms(20);
    }
}