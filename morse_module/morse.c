// morse.c
// Morse vibration module, with Wi-Fi and protothreads.
// - 3x4 keypad: rows on GP9-GP12 (through 330 ohm resistors), columns on GP13-GP15
//   Keypad scanning is adapted from V. Hunter Adams' ECE 4760 keypad code.
// - Vibration motor on GP16, switched through an NPN transistor
// - Onboard LED (green) for feedback
// - Joins the central's "bomb_net" network and sends a STATUS heartbeat every 100 ms
//
// How to play:
//   1. Press * : the motor buzzes a digit (0-9) in Morse code
//   2. Press the digit you think it was
//        wrong -> LED blinks 5 times (strike); press * to feel it again
//        right -> LED stays on (module solved)
//   3. Press # after solving to start a new round (testing only; later the
//      central's START message starts new rounds)
//
// Threads (protothreads, so nothing blocks the heartbeat):
//   protothread_keypad : scans the keypad, runs the game logic
//   protothread_morse  : buzzes the Morse code without blocking
//   protothread_led    : LED feedback (strike blinks, solved)
//   protothread_net    : heartbeat to the central

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "pico/cyw43_arch.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "protocol.h"
#include "pt_cornell_rp2040_v1_4.h"

// ---- Pins ------------------------------------------------------------------
#define BASE_KEYPAD_PIN 9      // GP9-GP12 = rows 1-4, GP13-GP15 = columns 1-3
#define MOTOR_PIN       16

// ---- Network ---------------------------------------------------------------
#define BOMB_SSID       "bomb_net"
#define BOMB_PASSWORD   "defuseme123"
#define CENTRAL_IP      "192.168.4.1"
#define MY_MODULE_TYPE  MOD_MORSE
#define HEARTBEAT_MS    100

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
    "-----", ".----", "..---", "...--", "....-",
    ".....", "-....", "--...", "---..", "----.",
};

// ---- Game state (shared between threads) -----------------------------------
typedef enum {
    GAME_WAITING_FOR_STAR,     // round ready, waiting for the player to press *
    GAME_WAITING_FOR_ANSWER,   // code has been played, waiting for a digit
    GAME_SOLVED
} game_state_t;

static volatile game_state_t game_state;
static volatile int  target_digit;
static volatile int  strikes = 0;           // total strikes on this module
static volatile bool play_requested = false; // keypad thread -> morse thread
static volatile bool playing = false;        // true while the motor is buzzing a code
static volatile int  strike_blinks = 0;      // keypad thread -> LED thread

// Set by the network receive callback, handled by the keypad thread
static volatile bool     start_requested = false;
static volatile uint32_t start_seed = 0;
static volatile uint32_t last_ack_ms = 0;

// ---- Network state ---------------------------------------------------------
static struct udp_pcb *game_pcb;
static ip_addr_t central_addr;
static uint8_t seq = 0;

// ===========================================================================
// Hardware helpers
// ===========================================================================
static void set_led(bool on) {
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

static void motor_init(void) {
    gpio_init(MOTOR_PIN);
    gpio_set_dir(MOTOR_PIN, GPIO_OUT);
    gpio_put(MOTOR_PIN, 0);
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
// Network
// ===========================================================================

// Runs in the background Wi-Fi context: only set flags here, keep it short
static void on_udp_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                        const ip_addr_t *addr, u16_t port) {
    if (p == NULL) return;
    if (p->tot_len >= sizeof(packet_t)) {
        packet_t pkt;
        pbuf_copy_partial(p, &pkt, sizeof(packet_t), 0);

        if (pkt.type == MSG_ACK) {
            last_ack_ms = to_ms_since_boot(get_absolute_time());
        } else if (pkt.type == MSG_START) {
            start_seed = pkt.value;      // the round's random seed from the central
            start_requested = true;      // the keypad thread starts the new round
        }
    }
    pbuf_free(p);
}

// Called from threads, so it takes the lwIP lock
static void send_packet(uint8_t type, uint8_t state, uint32_t value) {
    packet_t pkt = { .type = type, .module_type = MY_MODULE_TYPE,
                     .seq = seq++, .state = state, .value = value };

    cyw43_arch_lwip_begin();
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, sizeof(packet_t), PBUF_RAM);
    if (p != NULL) {
        memcpy(p->payload, &pkt, sizeof(packet_t));
        udp_sendto(game_pcb, p, &central_addr, GAME_PORT);
        pbuf_free(p);
    }
    cyw43_arch_lwip_end();
}

static void connect_to_bomb_net(void) {
    cyw43_arch_enable_sta_mode();
    printf("Connecting to %s...\n", BOMB_SSID);
    while (true) {
        int err = cyw43_arch_wifi_connect_timeout_ms(BOMB_SSID, BOMB_PASSWORD,
                                                     CYW43_AUTH_WPA2_AES_PSK, 10000);
        if (err == 0) break;                       // joined

        // Blink code: count the blinks to see why it failed
        int blinks;
        if      (err == PICO_ERROR_TIMEOUT)        blinks = 2;  // found nothing in 10 s
        else if (err == PICO_ERROR_BADAUTH)        blinks = 3;  // wrong password
        else if (err == PICO_ERROR_CONNECT_FAILED) blinks = 4;  // network not found / refused
        else                                       blinks = 1;  // something else
        printf("  failed (err %d), retrying\n", err);

        for (int i = 0; i < blinks; i++) {
            set_led(true);  sleep_ms(250);
            set_led(false); sleep_ms(250);
        }
        sleep_ms(1500);                            // pause so the groups are easy to count
    }
    printf("Connected, my IP: %s\n", ip4addr_ntoa(netif_ip4_addr(netif_default)));
}
static bool open_udp(void) {
    ipaddr_aton(CENTRAL_IP, &central_addr);
    cyw43_arch_lwip_begin();
    game_pcb = udp_new_ip_type(IPADDR_TYPE_ANY);
    if (game_pcb == NULL || udp_bind(game_pcb, IP_ANY_TYPE, 0) != ERR_OK) {
        cyw43_arch_lwip_end();
        return false;
    }
    udp_recv(game_pcb, on_udp_recv, NULL);
    cyw43_arch_lwip_end();
    return true;
}

// ===========================================================================
// Game logic
// ===========================================================================
static void new_round(uint32_t seed) {
    target_digit = seed % 10;
    game_state = GAME_WAITING_FOR_STAR;
    strike_blinks = 0;
    printf("New round: target digit is %d (%s)\n", target_digit, MORSE_DIGITS[target_digit]);
}

static void handle_key(int key) {
    if (playing) return;   // ignore the keypad while the code is buzzing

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
            if (key == KEY_HASH) new_round(get_rand_32());   // testing: play again
            break;
    }
}

// ===========================================================================
// Threads
// ===========================================================================

// Scans the keypad about 30 times per second and runs the game logic
static PT_THREAD(protothread_keypad(struct pt *pt)) {
    PT_BEGIN(pt);
    while (1) {
        if (start_requested) {             // the central started a new round
            start_requested = false;
            new_round(start_seed);
        }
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
        PT_YIELD_UNTIL(pt, play_requested);
        play_requested = false;
        playing = true;
        printf("Playing Morse code\n");

        code = MORSE_DIGITS[target_digit];
        for (i = 0; code[i] != '\0'; i++) {
            gpio_put(MOTOR_PIN, 1);
            PT_YIELD_usec((code[i] == '.' ? DOT_MS : DASH_MS) * 1000);
            gpio_put(MOTOR_PIN, 0);
            PT_YIELD_usec(GAP_MS * 1000);
        }

        playing = false;
        if (game_state == GAME_WAITING_FOR_STAR) game_state = GAME_WAITING_FOR_ANSWER;
    }
    PT_END(pt);
}

// LED: 5 fast blinks after a strike, solid on when solved, otherwise off
static PT_THREAD(protothread_led(struct pt *pt)) {
    static bool led_now = false;
    PT_BEGIN(pt);
    while (1) {
        if (strike_blinks > 0) {
            set_led(true);  PT_YIELD_usec(80000);
            set_led(false); PT_YIELD_usec(80000);
            strike_blinks--;
            led_now = false;
        } else {
            bool want = (game_state == GAME_SOLVED);
            if (want != led_now) {          // only talk to the Wi-Fi chip when it changes
                set_led(want);
                led_now = want;
            }
            PT_YIELD_usec(20000);
        }
    }
    PT_END(pt);
}

#define RECONNECT_RETRY_MS 5000

static PT_THREAD(protothread_net(struct pt *pt)) {
    static uint32_t last_try_ms = 0;
    PT_BEGIN(pt);
    while (1) {
        uint32_t now = to_ms_since_boot(get_absolute_time());
        int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);

        if (link == CYW43_LINK_UP) {
            uint8_t state = (game_state == GAME_SOLVED) ? STATE_SOLVED : STATE_ACTIVE;
            send_packet(MSG_STATUS, state, (uint32_t)strikes);
        } else {
            set_led(true);                    // DEBUG: LED on = link is down
            if (now - last_try_ms > RECONNECT_RETRY_MS) {
                printf("Link lost (status %d), reconnecting...\n", link);
                cyw43_arch_wifi_connect_async(BOMB_SSID, BOMB_PASSWORD,
                                              CYW43_AUTH_WPA2_AES_PSK);
                last_try_ms = now;
            }
        }
        PT_YIELD_usec(HEARTBEAT_MS * 1000);
    }
    PT_END(pt);
}
// ===========================================================================
// Main
// ===========================================================================
int main(void) {
    stdio_init_all();

    if (cyw43_arch_init_with_country(CYW43_COUNTRY_USA)) {
        printf("Wi-Fi chip failed to start\n");
        return 1;
    }

    keypad_init();
    motor_init();

    connect_to_bomb_net();          // blinks fast until it joins bomb_net
    if (!open_udp()) {
        printf("Failed to open UDP socket\n");
        return 1;
    }
    send_packet(MSG_HELLO, STATE_WAITING, 0);

    new_round(get_rand_32());       // until the central sends START
    set_led(false);

    pt_add_thread(protothread_keypad);
    pt_add_thread(protothread_morse);
    pt_add_thread(protothread_led);
    pt_add_thread(protothread_net);
    pt_schedule_start;              // runs the threads forever
}