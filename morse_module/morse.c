// morse.c
// Morse vibration module: game + Wi-Fi + talking to the central (see protocol.h).
// - 3x4 keypad: rows on GP9-GP12 (through 330 ohm resistors), columns on GP13-GP15
//   Keypad scanning is adapted from V. Hunter Adams' ECE 4760 keypad code.
// - Vibration motor on GP16, switched through an NPN transistor
// - Green LED on GP17 (330 ohm): on when the puzzle is solved
// - Onboard LED: connection status at boot, then 5 fast blinks on a strike
// - Joins the phone hotspot at boot (same code as wifi_demo.c)
//
// The central runs the game. Until it says a round is running (the timer was
// started), the keypad and motor do nothing. When time runs out or the bomb
// explodes, they stop again. Each new round picks a new digit.
//
// How to play (while a round is running):
//   1. Press * : the motor buzzes a digit (0-9) in Morse code
//   2. Press the digit you think it was
//        wrong -> strike: onboard LED blinks 5 times and the central counts it
//                 (buzzer, strike LED); press * to feel the code again
//        right -> green LED turns on (module solved)
//
// When the game ends (central decides):
//   won  -> green LED stays on
//   lost -> one long 1 s buzz, onboard LED stays on until the next round
//
// Talking to the central, about 10 times a second:
//   we send    MSG_STATUS: our state (active / solved) + this round's strike total
//              -> a strike = the total goes up; solved = STATE_SOLVED
//   it replies MSG_ACK:    game phase + round number
//              -> RUNNING = game has begun, WON = completed,
//                 LOST = not solved (3 strikes or time out)
// We broadcast until the central first replies, then send straight to it.
// If it goes quiet for 2 s, we stop playing and go back to broadcasting.
//
// Onboard LED while connecting (same as wifi_demo.c):
//   solid on            = connection attempt in progress (up to 30 s)
//   2 / 3 / 4 blinks    = attempt failed: not found or timeout / wrong password / refused
//   3 quick blinks, off = connected, game ready
//
// Threads (protothreads):
//   protothread_keypad : scans the keypad, runs the game logic
//   protothread_morse  : buzzes the Morse code without blocking
//   protothread_led    : LED feedback (onboard: strike blinks, GP17 green: solved)
//   protothread_net    : talks to the central, starts/stops rounds

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "pico/cyw43_arch.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "protocol.h"
#include "wifi_config.h"     // WIFI_SSID / WIFI_PASSWORD (kept out of Git)
#include "pt_cornell_rp2040_v1_4.h"

// ---- Testing switch ----------------------------------------------------------
// STANDALONE_MODE 1: play without the central. The puzzle is active right after
//                    Wi-Fi connects; press * to feel the code, then the digit.
//                    After solving, press # for a new digit.
// STANDALONE_MODE 0: normal game: the keypad only works while the central's
//                    countdown is running.
#define STANDALONE_MODE 0

// ---- Pins ------------------------------------------------------------------
#define BASE_KEYPAD_PIN 9      // GP9-GP12 = rows 1-4, GP13-GP15 = columns 1-3
#define MOTOR_PIN       16
#define SOLVED_LED_PIN  17     // green LED: on only when the puzzle is solved

// ---- Wi-Fi (same settings as wifi_demo.c) ----------------------------------
// Network name and password live in wifi_config.h, which Git ignores.
uint32_t country = CYW43_COUNTRY_USA;
uint32_t auth    = CYW43_AUTH_WPA2_MIXED_PSK;

// ---- Morse timing (milliseconds) -------------------------------------------
#define DOT_MS   200
#define DASH_MS  (3 * DOT_MS)  // standard Morse: a dash is 3 dots long
#define GAP_MS   DOT_MS        // pause between dots and dashes inside one digit
#define LOSE_BUZZ_MS 1000      // one long buzz when the bomb is lost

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
    "-----", ".----", "..---", "...--", "....-",
    ".....", "-....", "--...", "---..", "----.",
};

// ---- Talking to the central ------------------------------------------------
#define NET_PERIOD_US      100000   // send a status packet every 100 ms
#define CENTRAL_TIMEOUT_MS 2000     // no reply this long = central lost

static struct udp_pcb *net_pcb;
// Written by the receive callback (background Wi-Fi interrupt)
static volatile bool     central_known = false;  // have we had a reply yet?
static ip_addr_t         central_addr;            // where the last reply came from
static volatile uint8_t  central_phase = PHASE_IDLE;
static volatile uint16_t central_round = 0;
static volatile uint32_t last_reply_ms = 0;

// ---- Game state (shared between threads) -----------------------------------
typedef enum {
    GAME_WAITING_FOR_STAR,     // round ready, waiting for the player to press *
    GAME_WAITING_FOR_ANSWER,   // code has been played, waiting for a digit
    GAME_SOLVED
} game_state_t;

static volatile game_state_t game_state = GAME_WAITING_FOR_STAR;
static volatile bool game_active = false;    // true only while the central's round is running
static volatile bool have_round = false;     // have we played any round yet?
static volatile uint16_t my_round = 0;       // the central's round we're playing
static volatile int  target_digit;
static volatile int  strikes = 0;            // strikes on this module in this round
static volatile bool play_requested = false; // keypad thread -> morse thread
static volatile bool playing = false;        // true while the motor is buzzing a code
static volatile int  strike_blinks = 0;      // keypad thread -> LED thread

// How the central says the round ended (reset when a new round starts)
#define RESULT_NONE 0
#define RESULT_WON  1
#define RESULT_LOST 2
static volatile int  game_result = RESULT_NONE;
static volatile bool lose_buzz_requested = false;   // net thread -> morse thread

// ===========================================================================
// Hardware helpers
// ===========================================================================
static void onboard_led(bool on) {
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

static void motor_init(void) {
    gpio_init(MOTOR_PIN);
    gpio_set_dir(MOTOR_PIN, GPIO_OUT);
    gpio_put(MOTOR_PIN, 0);
}

static void solved_led_init(void) {
    gpio_init(SOLVED_LED_PIN);
    gpio_set_dir(SOLVED_LED_PIN, GPIO_OUT);
    gpio_put(SOLVED_LED_PIN, 0);        // off until solved
}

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

// Debounce FSM: returns a key index ONCE when a press is confirmed, otherwise -1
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
            if (key == possible_key) { state = PRESSED; return key; }
            state = NOT_PRESSED;
            break;
        case PRESSED:
            if (key != possible_key) state = MAYBE_NOT_PRESSED;
            break;
        case MAYBE_NOT_PRESSED:
            state = (key == possible_key) ? PRESSED : NOT_PRESSED;
            break;
    }
    return -1;
}

// ===========================================================================
// Wi-Fi (same as wifi_demo.c)
// ===========================================================================

// Blink the onboard LED n times, then pause, so the count is easy to read
static void blink_code(int n) {
    for (int i = 0; i < n; i++) {
        onboard_led(true);  sleep_ms(250);
        onboard_led(false); sleep_ms(250);
    }
    sleep_ms(1500);
}

// Call after cyw43_arch_init. Keeps retrying until connected.
static void connectWifi(const char *ssid, const char *pass, uint32_t auth) {
    cyw43_arch_enable_sta_mode();

    int attempt = 1;
    while (true) {
        printf("Attempt %d: connecting to '%s' . . . \n", attempt, ssid);
        onboard_led(true);                     // solid on = attempt in progress

        int err = cyw43_arch_wifi_connect_timeout_ms(ssid, pass, auth, 30000);
        onboard_led(false);
        if (err == 0) break;

        int blinks;
        if      (err == PICO_ERROR_TIMEOUT)        blinks = 2;   // not found / timeout
        else if (err == PICO_ERROR_BADAUTH)        blinks = 3;   // wrong password
        else if (err == PICO_ERROR_CONNECT_FAILED) blinks = 4;   // refused
        else                                       blinks = 1;   // something else
        printf("  failed, error %d (%d blinks)\n", err, blinks);
        blink_code(blinks);
        attempt++;
    }

    printf("Connected! IP: %s\n", ip4addr_ntoa(netif_ip_addr4(netif_default)));

    // 3 quick blinks = connected, game ready
    for (int i = 0; i < 3; i++) {
        onboard_led(true);  sleep_ms(80);
        onboard_led(false); sleep_ms(80);
    }
}

// ===========================================================================
// Game logic
// ===========================================================================
static void new_round(uint32_t seed) {
    target_digit = seed % 10;
    game_state = GAME_WAITING_FOR_STAR;
    strikes = 0;
    strike_blinks = 0;
    game_result = RESULT_NONE;
    printf("New round: target digit is %d (%s)\n", target_digit, MORSE_DIGITS[target_digit]);
}

static void handle_key(int key) {
    if (!game_active) return;   // no round running: ignore the keypad
    if (playing) return;        // ignore the keypad while the code is buzzing

    switch (game_state) {
        case GAME_WAITING_FOR_STAR:
        case GAME_WAITING_FOR_ANSWER:
            if (key == KEY_STAR) {
                play_requested = true;              // the morse thread does the buzzing
            } else if (key <= 9 && game_state == GAME_WAITING_FOR_ANSWER) {
                if (key == target_digit) {
                    game_state = GAME_SOLVED;
                    printf("Pressed %d: CORRECT, module solved\n", key);
                } else {
                    strikes++;
                    strike_blinks = 5;              // the LED thread does the blinking
                    printf("Pressed %d: WRONG, strike %d\n", key, strikes);
                }
            }
            break;

        case GAME_SOLVED:
#if STANDALONE_MODE
            if (key == KEY_HASH) new_round(get_rand_32());   // standalone: play again
#endif
            break;              // solved: nothing to do until the central starts a new round
    }
}

// ===========================================================================
// Talking to the central (see protocol.h)
// ===========================================================================

// Runs in the background Wi-Fi interrupt: only copy the reply into variables
static void on_udp_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                        const ip_addr_t *addr, u16_t port) {
    if (p == NULL) return;
    packet_t pkt;
    bool ok = p->tot_len >= sizeof(packet_t);
    if (ok) pbuf_copy_partial(p, &pkt, sizeof(packet_t), 0);
    pbuf_free(p);
    if (!ok || pkt.type != MSG_ACK) return;

    ip_addr_copy(central_addr, *addr);   // send straight here from now on
    central_phase = pkt.state;
    central_round = ACK_ROUND(pkt.value);   // (top half is game progress, used by the fuse)
    last_reply_ms = to_ms_since_boot(get_absolute_time());
    if (!central_known) printf("Central found at %s\n", ipaddr_ntoa(addr));
    central_known = true;
}

// Open a UDP socket on any free port; the central replies to that port
static bool net_init(void) {
    cyw43_arch_lwip_begin();
    net_pcb = udp_new_ip_type(IPADDR_TYPE_ANY);
    bool ok = net_pcb != NULL && udp_bind(net_pcb, IP_ANY_TYPE, 0) == ERR_OK;
    if (ok) udp_recv(net_pcb, on_udp_recv, NULL);
    cyw43_arch_lwip_end();
    if (!ok) printf("Failed to open UDP socket\n");
    return ok;
}

// Send one MSG_STATUS: to the central if we know it, otherwise broadcast
static void send_status(uint8_t seq) {
    uint8_t state = !game_active ? STATE_WAITING
                  : (game_state == GAME_SOLVED ? STATE_SOLVED : STATE_ACTIVE);
    packet_t pkt = { .type = MSG_STATUS, .module_type = MOD_MORSE, .seq = seq,
                     .state = state, .value = STATUS_VALUE(my_round, strikes) };

    cyw43_arch_lwip_begin();
    ip_addr_t dest;
    if (central_known) {
        ip_addr_copy(dest, central_addr);
    } else {
        // Broadcast address of the hotspot's network (our IP with the host bits set)
        struct netif *n = netif_default;
        ip_addr_set_ip4_u32(&dest, ip4_addr_get_u32(netif_ip4_addr(n)) |
                                   ~ip4_addr_get_u32(netif_ip4_netmask(n)));
    }
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, sizeof(packet_t), PBUF_RAM);
    if (p != NULL) {
        memcpy(p->payload, &pkt, sizeof(packet_t));
        udp_sendto(net_pcb, p, &dest, GAME_PORT);
        pbuf_free(p);
    }
    cyw43_arch_lwip_end();
}

// ===========================================================================
// Threads
// ===========================================================================

// Every 100 ms: send our status, then start or stop play to match the central
static PT_THREAD(protothread_net(struct pt *pt)) {
    static uint8_t seq = 0;
    PT_BEGIN(pt);
    while (1) {
        send_status(seq++);

        uint32_t now = to_ms_since_boot(get_absolute_time());
        if (central_known && now - last_reply_ms > CENTRAL_TIMEOUT_MS) {
            printf("Central lost, broadcasting again\n");
            central_known = false;
        }

#if !STANDALONE_MODE   // standalone: we run our own round, ignore the central's phase
        bool running = central_known && central_phase == PHASE_RUNNING;
        if (running && (!have_round || central_round != my_round)) {
            my_round = central_round;              // the central started a new round
            have_round = true;
            new_round(get_rand_32());
        }
        if (running != game_active) {
            game_active = running;
            if (!running) gpio_put(MOTOR_PIN, 0);
            printf(running ? "Round %u: playing\n" : "Round %u: stopped\n", my_round);
        }

        // The central says how our round ended: won (completed) or lost
        // (3 strikes or time out). React once per round.
        if (central_known && have_round && central_round == my_round &&
            game_result == RESULT_NONE) {
            if (central_phase == PHASE_WON) {
                game_result = RESULT_WON;
                printf("Round %u: WON, bomb defused\n", my_round);
            } else if (central_phase == PHASE_LOST) {
                game_result = RESULT_LOST;
                lose_buzz_requested = true;        // the morse thread does the long buzz
                printf("Round %u: LOST\n", my_round);
            }
        }
#endif

        PT_YIELD_usec(NET_PERIOD_US);
    }
    PT_END(pt);
}

// Scans the keypad about 30 times per second and runs the game logic
static PT_THREAD(protothread_keypad(struct pt *pt)) {
    PT_BEGIN(pt);
    while (1) {
        int key = get_key_press();
        if (key != -1) handle_key(key);
        PT_YIELD_usec(30000);
    }
    PT_END(pt);
}

// Buzzes the Morse code, yielding between buzzes instead of sleeping
static PT_THREAD(protothread_morse(struct pt *pt)) {
    static int i;
    static const char *code;
    PT_BEGIN(pt);
    while (1) {
        PT_YIELD_UNTIL(pt, play_requested || lose_buzz_requested);

        if (lose_buzz_requested) {             // bomb lost: one long buzz
            lose_buzz_requested = false;
            play_requested = false;
            playing = true;
            gpio_put(MOTOR_PIN, 1);
            PT_YIELD_usec(LOSE_BUZZ_MS * 1000);
            gpio_put(MOTOR_PIN, 0);
            playing = false;
            continue;
        }

        play_requested = false;
        playing = true;
        printf("Playing Morse code\n");

        code = MORSE_DIGITS[target_digit];
        for (i = 0; code[i] != '\0' && game_active; i++) {   // stop early if the round ends
            gpio_put(MOTOR_PIN, 1);
            PT_YIELD_usec((code[i] == '.' ? DOT_MS : DASH_MS) * 1000);
            gpio_put(MOTOR_PIN, 0);
            PT_YIELD_usec(GAP_MS * 1000);
        }
        gpio_put(MOTOR_PIN, 0);

        playing = false;
        if (game_active && game_state == GAME_WAITING_FOR_STAR) game_state = GAME_WAITING_FOR_ANSWER;
    }
    PT_END(pt);
}

// LEDs:
//   onboard LED      -> 5 fast blinks after a strike; solid on after a lost game
//   green LED (GP17) -> on while the module is solved, and after a won game
static PT_THREAD(protothread_led(struct pt *pt)) {
    static bool onboard_now = false;
    PT_BEGIN(pt);
    while (1) {
        gpio_put(SOLVED_LED_PIN, game_state == GAME_SOLVED || game_result == RESULT_WON);

        if (strike_blinks > 0) {
            onboard_led(true);  PT_YIELD_usec(80000);
            onboard_led(false); PT_YIELD_usec(80000);
            strike_blinks--;
            onboard_now = false;
        } else {
            bool want = (game_result == RESULT_LOST);
            if (want != onboard_now) {        // only talk to the Wi-Fi chip when it changes
                onboard_led(want);
                onboard_now = want;
            }
            PT_YIELD_usec(20000);
        }
    }
    PT_END(pt);
}

// ===========================================================================
// Main
// ===========================================================================
int main(void) {
    stdio_init_all();

    keypad_init();
    motor_init();
    solved_led_init();

    if (cyw43_arch_init_with_country(country)) {
        printf("Wi-Fi chip failed to start\n");
        return 1;
    }

    connectWifi(WIFI_SSID, WIFI_PASSWORD, auth);   // waits here until connected
    if (!net_init()) return 1;

#if STANDALONE_MODE
    game_active = true;                   // play right away, no central needed
    new_round(get_rand_32());
    printf("Standalone mode: press * to feel the code\n");
#else
    // No round yet: protothread_net starts one when the central says so
#endif

    pt_add_thread(protothread_keypad);
    pt_add_thread(protothread_morse);
    pt_add_thread(protothread_led);
    pt_add_thread(protothread_net);
    pt_schedule_start;                    // runs the threads forever
}