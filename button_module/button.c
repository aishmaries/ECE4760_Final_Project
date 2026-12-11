// button.c
// Bird button module (needy module): a bird starts singing, press its colour.
//
// Hardware:
//   Buttons (to GND, internal pull-ups):  GP0 red, GP1 yellow, GP2 blue, GP3 brown
//   Button LEDs (GPIO -> 330 ohm -> LED -> GND): GP6 red, GP7 yellow, GP8 blue, GP9 brown
//   Green "solved" LED: GP17 -> 330 ohm -> LED -> GND
//   Onboard LED: Wi-Fi status at boot, then slow blinking while looking for the central
//
// How it plays:
//   1. The central starts the game (fuse limit switch or start button).
//   2. At a random moment between 1 minute after the start and 1 minute before
//      the end, this module picks a random bird and tells the central to play
//      its song (the bird number goes in every STATUS packet; see protocol.h).
//   3. While the bird sings, the four button LEDs flicker on and off.
//   4. The player presses the button for that bird:
//        red = northern cardinal, yellow = goldfinch, blue = blue jay,
//        brown = Montezuma oropendola
//      right -> song stops, button LEDs off, green LED on (module solved)
//      wrong -> strike: all button LEDs flash, the central counts it, keep trying
//   5. When the game ends (won or lost), the song stops and the LEDs go off.
//
// Talking to the central (same as the Morse and fuse modules):
//   we send    MSG_STATUS every 100 ms: state + STATUS_VALUE_BIRD(round, bird, strikes)
//   it replies MSG_ACK: game phase + round + progress (how much of the game has passed)

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "pico/cyw43_arch.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "protocol.h"
#include "wifi_config.h"     // WIFI_SSID / WIFI_PASSWORD (kept out of Git)

// ---- Testing switch ----------------------------------------------------------
// QUICK_TEST 1: the bird starts 10 s after the game starts (instead of a random
//               time 1 minute in to 1 minute before the end), for quick testing.
#define QUICK_TEST 0

// ---- Pins ------------------------------------------------------------------
#define NUM_BUTTONS     4
static const uint BUTTON_PINS[NUM_BUTTONS] = {0, 1, 2, 3};   // red, yellow, blue, brown
static const uint LED_PINS[NUM_BUTTONS]    = {6, 7, 8, 9};   // LED in / next to each button
#define SOLVED_LED_PIN  17

// ---- Timing ----------------------------------------------------------------
#define BIRD_EARLIEST_S   60                    // not in the first minute
#define BIRD_LATEST_S     (GAME_SECONDS - 60)   // not in the last minute
#define FLICKER_MS        200                   // button LEDs change this often while singing
#define STRIKE_FLASH_MS   600                   // all LEDs flash this long after a wrong press

// ---- Wi-Fi / network -------------------------------------------------------
#define WIFI_COUNTRY       CYW43_COUNTRY_USA
#define WIFI_AUTH          CYW43_AUTH_WPA2_MIXED_PSK
#define NET_PERIOD_MS      100
#define CENTRAL_TIMEOUT_MS 2000
#define LOOP_MS            10
#define DEBOUNCE_READS     3                    // same reading 3 times in a row = 30 ms

static const char *BIRD_NAMES[] = {"none", "northern cardinal (red)", "goldfinch (yellow)",
                                   "blue jay (blue)", "Montezuma oropendola (brown)"};

// ---- What we've heard from the central (written by the receive callback) ----
static struct udp_pcb *net_pcb;
static volatile bool     central_known = false;
static ip_addr_t         central_addr;
static volatile uint8_t  central_phase = PHASE_IDLE;
static volatile uint16_t central_round = 0;
static volatile uint16_t central_progress = 0;
static volatile uint32_t last_reply_ms = 0;

// ---- The puzzle ------------------------------------------------------------
typedef enum {
    PUZZLE_WAITING,   // round running, bird hasn't started yet
    PUZZLE_SINGING,   // bird is singing: waiting for the right button
    PUZZLE_SOLVED
} puzzle_state_t;

static bool           game_active = false;   // central's round is running
static bool           have_round = false;
static uint16_t       my_round = 0;
static puzzle_state_t puzzle = PUZZLE_WAITING;
static uint8_t        bird = BIRD_NONE;      // this round's bird (bird_t)
static uint32_t       bird_start_s = 0;      // when it starts, seconds into the game
static int            strikes = 0;           // this round
static uint32_t       strike_flash_until = 0;

// ===========================================================================
// Hardware helpers
// ===========================================================================
static void onboard_led(bool on) {
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

static void set_button_leds(uint32_t mask) {   // bit i = LED i on
    for (int i = 0; i < NUM_BUTTONS; i++) gpio_put(LED_PINS[i], (mask >> i) & 1);
}

static void pins_init(void) {
    for (int i = 0; i < NUM_BUTTONS; i++) {
        gpio_init(BUTTON_PINS[i]);
        gpio_set_dir(BUTTON_PINS[i], GPIO_IN);
        gpio_pull_up(BUTTON_PINS[i]);            // pressed pulls it to GND

        gpio_init(LED_PINS[i]);
        gpio_set_dir(LED_PINS[i], GPIO_OUT);
        gpio_put(LED_PINS[i], 0);
    }
    gpio_init(SOLVED_LED_PIN);
    gpio_set_dir(SOLVED_LED_PIN, GPIO_OUT);
    gpio_put(SOLVED_LED_PIN, 0);
}

// ===========================================================================
// Wi-Fi (same as the other modules)
// ===========================================================================
static void blink_code(int n) {
    for (int i = 0; i < n; i++) {
        onboard_led(true);  sleep_ms(250);
        onboard_led(false); sleep_ms(250);
    }
    sleep_ms(1500);
}

//   solid on            = connection attempt in progress (up to 30 s)
//   2 / 3 / 4 blinks    = attempt failed: not found or timeout / wrong password / refused
//   3 quick blinks, off = connected
static void connectWifi(const char *ssid, const char *pass, uint32_t auth) {
    cyw43_arch_enable_sta_mode();
    int attempt = 1;
    while (true) {
        printf("Attempt %d: connecting to '%s' . . . \n", attempt, ssid);
        onboard_led(true);
        int err = cyw43_arch_wifi_connect_timeout_ms(ssid, pass, auth, 30000);
        onboard_led(false);
        if (err == 0) break;

        int blinks;
        if      (err == PICO_ERROR_TIMEOUT)        blinks = 2;
        else if (err == PICO_ERROR_BADAUTH)        blinks = 3;
        else if (err == PICO_ERROR_CONNECT_FAILED) blinks = 4;
        else                                       blinks = 1;
        printf("  failed, error %d (%d blinks)\n", err, blinks);
        blink_code(blinks);
        attempt++;
    }
    printf("Connected! IP: %s\n", ip4addr_ntoa(netif_ip_addr4(netif_default)));
    for (int i = 0; i < 3; i++) {
        onboard_led(true);  sleep_ms(80);
        onboard_led(false); sleep_ms(80);
    }
}

// ===========================================================================
// Talking to the central (see protocol.h)
// ===========================================================================
static void on_udp_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                        const ip_addr_t *addr, u16_t port) {
    if (p == NULL) return;
    packet_t pkt;
    bool ok = p->tot_len >= sizeof(packet_t);
    if (ok) pbuf_copy_partial(p, &pkt, sizeof(packet_t), 0);
    pbuf_free(p);
    if (!ok || pkt.type != MSG_ACK) return;

    ip_addr_copy(central_addr, *addr);
    central_phase    = pkt.state;
    central_round    = ACK_ROUND(pkt.value);
    central_progress = ACK_PROGRESS(pkt.value);
    last_reply_ms    = to_ms_since_boot(get_absolute_time());
    if (!central_known) printf("Central found at %s\n", ipaddr_ntoa(addr));
    central_known = true;
}

static bool net_init(void) {
    cyw43_arch_lwip_begin();
    net_pcb = udp_new_ip_type(IPADDR_TYPE_ANY);
    bool ok = net_pcb != NULL && udp_bind(net_pcb, IP_ANY_TYPE, 0) == ERR_OK;
    if (ok) udp_recv(net_pcb, on_udp_recv, NULL);
    cyw43_arch_lwip_end();
    if (!ok) printf("Failed to open UDP socket\n");
    return ok;
}

// STATUS: our state, plus the bird the central should play right now (0 = none)
static void send_status(uint8_t seq) {
    uint8_t state = !game_active ? STATE_WAITING
                  : (puzzle == PUZZLE_SOLVED ? STATE_SOLVED : STATE_ACTIVE);
    uint8_t play  = (game_active && puzzle == PUZZLE_SINGING) ? bird : BIRD_NONE;
    packet_t pkt = { .type = MSG_STATUS, .module_type = MOD_BIRD, .seq = seq,
                     .state = state, .value = STATUS_VALUE_BIRD(my_round, play, strikes) };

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
// Puzzle
// ===========================================================================
static void new_round(void) {
    puzzle = PUZZLE_WAITING;
    strikes = 0;
    strike_flash_until = 0;
    bird = (uint8_t)(BIRD_CARDINAL + get_rand_32() % 4);
#if QUICK_TEST
    bird_start_s = 10;
#else
    uint32_t span = (BIRD_LATEST_S > BIRD_EARLIEST_S) ? (BIRD_LATEST_S - BIRD_EARLIEST_S) : 0;
    bird_start_s = BIRD_EARLIEST_S + get_rand_32() % (span + 1);
#endif
    printf("Round %u: %s will sing at %lu s\n", my_round, BIRD_NAMES[bird],
           (unsigned long)bird_start_s);
}

static void handle_press(int button, uint32_t now) {
    if (!game_active || puzzle != PUZZLE_SINGING) return;   // nothing to answer yet
    if (button + 1 == bird) {                                // buttons 0..3 = birds 1..4
        puzzle = PUZZLE_SOLVED;
        printf("Pressed %d: CORRECT, module solved\n", button);
    } else {
        strikes++;
        strike_flash_until = now + STRIKE_FLASH_MS;
        printf("Pressed %d: WRONG, strike %d\n", button, strikes);
    }
}

// ===========================================================================
// Main
// ===========================================================================
int main(void) {
    stdio_init_all();
    pins_init();

    if (cyw43_arch_init_with_country(WIFI_COUNTRY)) {
        printf("Wi-Fi chip failed to start\n");
        return 1;
    }
    connectWifi(WIFI_SSID, WIFI_PASSWORD, WIFI_AUTH);
    if (!net_init()) return 1;

    uint8_t  seq = 0;
    uint32_t last_net_ms = 0;
    uint32_t last_flicker_ms = 0;
    uint32_t flicker_mask = 0;
    bool     raw_last[NUM_BUTTONS] = {false};
    int      same[NUM_BUTTONS] = {0};
    bool     pressed[NUM_BUTTONS] = {false};
    bool     onboard_now = false;

    while (true) {
        uint32_t now = to_ms_since_boot(get_absolute_time());

        // 1. Buttons (debounced), act on the press
        for (int i = 0; i < NUM_BUTTONS; i++) {
            bool raw = !gpio_get(BUTTON_PINS[i]);
            same[i] = (raw == raw_last[i]) ? same[i] + 1 : 0;
            raw_last[i] = raw;
            if (same[i] >= DEBOUNCE_READS && raw != pressed[i]) {
                pressed[i] = raw;
                if (raw) handle_press(i, now);
            }
        }

        // 2. Every 100 ms: status to the central
        if (now - last_net_ms >= NET_PERIOD_MS) {
            last_net_ms = now;
            send_status(seq++);
            if (central_known && now - last_reply_ms > CENTRAL_TIMEOUT_MS) {
                printf("Central lost, broadcasting again\n");
                central_known = false;
            }
        }

        // 3. Follow the central's game
        bool running = central_known && central_phase == PHASE_RUNNING;
        if (running && (!have_round || central_round != my_round)) {
            my_round = central_round;
            have_round = true;
            new_round();
        }
        if (running != game_active) {
            game_active = running;
            printf(running ? "Round %u: playing\n" : "Round %u: stopped\n", my_round);
        }

        // 4. Time for the bird to sing?
        if (game_active && puzzle == PUZZLE_WAITING) {
            uint32_t elapsed_s = (uint32_t)central_progress * GAME_SECONDS / PROGRESS_MAX;
            if (elapsed_s >= bird_start_s) {
                puzzle = PUZZLE_SINGING;
                printf("Bird singing: %s\n", BIRD_NAMES[bird]);
            }
        }

        // 5. LEDs
        uint32_t mask = 0;
        if (game_active && puzzle == PUZZLE_SINGING) {
            if ((int32_t)(strike_flash_until - now) > 0) {
                mask = ((now / 75) % 2) ? 0xF : 0x0;          // wrong: all flash fast
            } else {
                if (now - last_flicker_ms >= FLICKER_MS) {     // flicker on and off
                    last_flicker_ms = now;
                    flicker_mask = get_rand_32() & 0xF;
                }
                mask = flicker_mask;
            }
        }
        set_button_leds(mask);
        gpio_put(SOLVED_LED_PIN, have_round && puzzle == PUZZLE_SOLVED);   // stays on until the next round

        bool want = !central_known && ((now / 500) % 2 == 0);   // searching for the central
        if (want != onboard_now) {
            onboard_led(want);
            onboard_now = want;
        }

        sleep_ms(LOOP_MS);
    }
}
