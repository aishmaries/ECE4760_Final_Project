


#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "hardware/spi.h"
#include "hardware/sync.h"
#include "pico/multicore.h"
#include "pico/cyw43_arch.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "wifi_config.h"     // WIFI_SSID / WIFI_PASSWORD (kept out of Git)
#include "protocol.h"        // packet format shared with the modules
#include "countdown.h"
#include "explosion.h"
#include "buzzer.h"
// Bird songs + win sound (Keira's birdsong version).
// 1 = use northern_cardinal.h, blue_jay.h, montezuma.h, goldfinch.h and yay.h.
// 0 = leave them out (smaller build); the bird module and win still work, silently.
#define ENABLE_BIRDSONG 1

#if ENABLE_BIRDSONG
#include "northern_cardinal.h"
#include "blue_jay.h"
#include "montezuma.h"
#include "goldfinch.h"
#include "yay.h"
#endif

// Which bird plays is chosen by the bird button module over Wi-Fi (see
// protocol.h: BIRD_CARDINAL, BIRD_GOLDFINCH, BIRD_BLUE_JAY, BIRD_MONTEZUMA).

// ---- Wi-Fi (same as morse_module) ----
// Onboard LED while connecting:
//   solid on            = connection attempt in progress (up to 30 s)
//   2 / 3 / 4 blinks    = attempt failed: not found or timeout / wrong password / refused
//   3 quick blinks, off = connected, timer ready
// After boot: LED turns back on if Wi-Fi drops (it keeps retrying every 10 s)
// and goes off again once reconnected.
#define WIFI_COUNTRY CYW43_COUNTRY_USA
#define WIFI_AUTH    CYW43_AUTH_WPA2_MIXED_PSK

// ---- Quick settings for testing ----
// AUTO_START_ON_WIFI 1: the countdown starts by itself as soon as Wi-Fi is
//                       connected (no start button needed). One round per boot.
// AUTO_START_ON_WIFI 0: wait for the start button on GP20 (normal game).
#define AUTO_START_ON_WIFI 0

// FUSE_STARTS_GAME 1: the fuse module's limit switch starts the game.
// FUSE_STARTS_GAME 0: ignore the fuse's start requests (fuse disabled).
#define FUSE_STARTS_GAME 1

// Speaker volume, 0-100 (%). Scales every sound: music, buzzer, explosion, birds.
#define VOLUME_PERCENT 30

// Minute beep: a short beep every time a full minute passes on the clock
// (9:00, 8:00, ... 1:00 left). MINUTE_BEEP 0 turns it off.
#define MINUTE_BEEP     1
#define BEEP_HZ         1000      // pitch
#define BEEP_MS         120       // length
#define BEEP_LOUDNESS   40        // 0-127, before VOLUME_PERCENT

// ---- Set the countdown start here (seconds, max 5999 = 99:59) ----
#define START_SECONDS GAME_SECONDS   // game length: change GAME_SECONDS in protocol.h (600 = 10 min)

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
volatile bool won = false;  // set by the win button (GP28); handled in timer()

// Sound requests: set by the button callback (core 0), played by core 1
#define SOUND_NONE      0
#define SOUND_BUZZER    1
#define SOUND_EXPLOSION 2
volatile int sound_req = SOUND_NONE;
volatile bool beep_req = false;          // minute beep: set by timer(), played by core 1
volatile bool bird_on = false;   // true while the birdsong should loop in the background
volatile uint8_t bird_choice = BIRD_NONE;   // which bird (bird_t), set from the bird module's request

#define DEBOUNCE_US 50000   // ignore extra edges within 50 ms of a press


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


// Core 1: waits for a sound request and plays it, so core 0 keeps the display scanning
// static void core1_audio(void) {
//     while (true) {
//         int req = sound_req;
//         if (req == SOUND_BUZZER) {
//             sound_req = SOUND_NONE;
//             play_clip(buzzer, BUZZER_LEN, BUZZER_SAMPLE_RATE);
//         } else if (req == SOUND_EXPLOSION) {
//             sound_req = SOUND_NONE;
//             play_clip(explosion, EXPLOSION_LEN, EXPLOSION_SAMPLE_RATE);
//         } else {
//             tight_loop_contents();
//         }
//     }
// }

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
    uint8_t  last_bird = BIRD_NONE;
    uint32_t beep_left = 0;                  // samples of minute beep still to play
    uint32_t beep_phase = 0;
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
#if ENABLE_BIRDSONG
                sfx = (voice_t){yay, YAY_LEN, 0};
#endif
                music.data = NULL;          // winning ends the countdown music
            }
        }

        if (beep_req) {                          // minute beep: its own voice, mixes on top
            beep_req = false;
            beep_left = 22050u * BEEP_MS / 1000u;
            beep_phase = 0;
        }

        int32_t mix = 0;
        if (beep_left) {                         // square wave at BEEP_HZ
            mix += ((beep_phase * 2 * BEEP_HZ / 22050u) % 2) ? BEEP_LOUDNESS : -BEEP_LOUDNESS;
            beep_phase++;
            beep_left--;
        }
        if (music.data) {
            mix += ((int32_t)music.data[music.pos] - 128) / 2;   // music at half volume
            if (++music.pos >= music.len) music.data = NULL;
        }
        if (sfx.data) {
            mix += (int32_t)sfx.data[sfx.pos] - 128;            // effects at full volume
            if (++sfx.pos >= sfx.len) sfx.data = NULL;
        }
#if ENABLE_BIRDSONG
        // Bird loop: plays only when nothing else is, so the countdown and buzzer take priority
        uint8_t bird = bird_choice;
        if (bird != last_bird) {                 // a different bird: start its song from the top
            last_bird = bird;
            bird_pos = 0;
        }
        if (bird_on && bird != BIRD_NONE && !music.data && !sfx.data) {
            switch (bird) {
            case BIRD_CARDINAL:
                mix += (int32_t)northern_cardinal[bird_pos] - 128;
                if (++bird_pos >= NORTHERN_CARDINAL_LEN) bird_pos = 0;
                break;
            case BIRD_GOLDFINCH:
                mix += (int32_t)goldfinch[bird_pos] - 128;
                if (++bird_pos >= GOLDFINCH_LEN) bird_pos = 0;
                break;
            case BIRD_BLUE_JAY:
                mix += (int32_t)blue_jay[bird_pos] - 128;
                if (++bird_pos >= BLUE_JAY_LEN) bird_pos = 0;
                break;
            case BIRD_MONTEZUMA:
                mix += (int32_t)montezuma[bird_pos] - 128;
                if (++bird_pos >= MONTEZUMA_LEN) bird_pos = 0;
                break;
            }
        } else if (!bird_on) {
            bird_pos = 0;                                            // restart from the top next time
        }
#else
        (void)bird_pos; (void)last_bird; (void)bird;                 // unused while birdsong is off
#endif

        mix = mix * VOLUME_PERCENT / 100;                            // overall volume
        if (mix >  127) mix =  127;
        if (mix < -128) mix = -128;
        dac_write((uint16_t)(mix + 128) << 4);
        wait_next_sample(22050);
    }
}

// ---- Wi-Fi helpers (same as morse_module) ----
static void onboard_led(bool on) {
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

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

    // 3 quick blinks = connected, then the LED stays off
    for (int i = 0; i < 3; i++) {
        onboard_led(true);  sleep_ms(80);
        onboard_led(false); sleep_ms(80);
    }
}

// Called from the timer loop. Every 0.5 s checks the Wi-Fi link:
//   link down -> onboard LED on, and a non-blocking reconnect every 10 s
//   link up   -> onboard LED off
// The LED is only written when the state changes, so the display loop isn't slowed.
#define WIFI_CHECK_US     500000
#define WIFI_RETRY_US   10000000
static void wifi_watch(void) {
    static uint64_t last_check_us = 0;
    static uint64_t last_retry_us = 0;
    static bool was_up = true;          // connectWifi() left us connected

    uint64_t now = time_us_64();
    if (now - last_check_us < WIFI_CHECK_US) return;
    last_check_us = now;

    int status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    bool up = (status == CYW43_LINK_UP);

    if (up != was_up) {
        onboard_led(!up);
        if (up) printf("Wi-Fi reconnected, IP: %s\n", ip4addr_ntoa(netif_ip_addr4(netif_default)));
        else    printf("Wi-Fi lost (status %d)\n", status);
        was_up = up;
        if (!up) last_retry_us = now - WIFI_RETRY_US;   // retry right away
    }

    // JOIN / NOIP mean a reconnect is already in progress; otherwise start one
    if (!up && status != CYW43_LINK_JOIN && status != CYW43_LINK_NOIP &&
        now - last_retry_us >= WIFI_RETRY_US) {
        last_retry_us = now;
        printf("Reconnecting to '%s'...\n", WIFI_SSID);
        cyw43_arch_wifi_connect_async(WIFI_SSID, WIFI_PASSWORD, WIFI_AUTH);
    }
}

// ---- Talking to the modules (see protocol.h) ----
// Every module sends MSG_STATUS about 10 times a second (broadcast until it
// learns our address). We answer each one with MSG_ACK carrying the game phase
// and round number:
//   PHASE_RUNNING = the game has begun, PHASE_WON = completed, PHASE_LOST =
//   not solved (3 strikes or time out), PHASE_IDLE = waiting for the start button.
// From each module's STATUS we take:
//   its strike total -> when it goes up, we count a strike
//   STATE_SOLVED     -> when every connected module is solved, the game is won
#define NUM_MODULE_TYPES 10                  // module_type_t values are 1..9
#define MODULE_TIMEOUT_MS 2000               // silent this long = report it as gone

static struct udp_pcb *game_pcb;
volatile uint8_t  game_phase = PHASE_IDLE;   // written by timer(), sent in every ACK
volatile uint16_t round_id   = 0;            // goes up by one every time the timer starts
volatile bool     start_request = false;     // fuse module's limit switch asked to start
volatile uint16_t game_progress = 0;         // 0..PROGRESS_MAX share of the countdown passed
volatile int      remote_strikes = 0;        // total strikes reported by modules (only the
                                             // receive callback adds to it; timer() applies them)

// Per module type: the round and strike total from its last packet
static uint16_t mod_round[NUM_MODULE_TYPES];
static uint16_t mod_strikes[NUM_MODULE_TYPES];
static uint32_t mod_last_seen_ms[NUM_MODULE_TYPES];
static bool     mod_solved[NUM_MODULE_TYPES];   // solved in round mod_round[t]
static uint8_t  mod_bird[NUM_MODULE_TYPES];     // bird it wants played right now (bird_t)

static const char *module_name(uint8_t type) {
    switch (type) {
        case MOD_WIRES:     return "wires";
        case MOD_KEYPAD:    return "keypad";
        case MOD_FREQUENCY: return "frequency";
        case MOD_MORSE:     return "morse";
        case MOD_CPU_PANEL: return "cpu panel";
        case MOD_DIAL:      return "dial";
        case MOD_FUSE:      return "fuse";
        case MOD_BIRD:      return "bird button";
        case MOD_RFID:      return "rfid";
        default:            return "unknown";
    }
}

// Runs in the background Wi-Fi interrupt: keep it short, only update variables.
static void on_udp_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                        const ip_addr_t *addr, u16_t port) {
    if (p == NULL) return;
    if (p->tot_len < sizeof(packet_t)) { pbuf_free(p); return; }   // not one of ours

    packet_t pkt;
    pbuf_copy_partial(p, &pkt, sizeof(packet_t), 0);
    pbuf_free(p);

    if (pkt.type != MSG_HELLO && pkt.type != MSG_STATUS && pkt.type != MSG_START) return;
    uint8_t t = pkt.module_type;
    if (t == 0 || t >= NUM_MODULE_TYPES) return;

    uint32_t now = to_ms_since_boot(get_absolute_time());
    if (now - mod_last_seen_ms[t] > MODULE_TIMEOUT_MS) {
        printf("%s module connected from %s\n", module_name(t), ipaddr_ntoa(addr));
    }
    mod_last_seen_ms[t] = now;

    // Fuse module's limit switch: start the game (timer() does it; ignored while counting)
    if (FUSE_STARTS_GAME && pkt.type == MSG_START && game_phase != PHASE_RUNNING && !start_request) {
        start_request = true;
        printf("%s module: START requested\n", module_name(t));
    }

    // Strikes: count how much this module's strike total went up in the current round
    if (pkt.type == MSG_STATUS) {
        uint16_t r = STATUS_ROUND(pkt.value);
        uint16_t s = STATUS_STRIKES(pkt.value);
        if (r != mod_round[t]) {           // module moved to a new round: its count restarts
            mod_round[t] = r;
            mod_strikes[t] = 0;
            mod_solved[t] = false;
            mod_bird[t] = BIRD_NONE;
        }

        // Bird request (bird button module): only counts in the running round
        uint8_t b = (game_phase == PHASE_RUNNING && r == round_id) ? STATUS_BIRD(pkt.value) : BIRD_NONE;
        if (b > BIRD_MONTEZUMA) b = BIRD_NONE;
        if (b != mod_bird[t]) {
            if (b != BIRD_NONE) printf("%s module: play bird %d\n", module_name(t), b);
            else                printf("%s module: stop bird\n", module_name(t));
            mod_bird[t] = b;
        }
        if (s > mod_strikes[t]) {
            if (game_phase == PHASE_RUNNING && r == round_id) {
                remote_strikes += s - mod_strikes[t];
                printf("%s module: strike (its total %d)\n", module_name(t), s);
            }
            mod_strikes[t] = s;
        }

        // Solved: remember it for this round (timer() checks if everyone is done)
        if (pkt.state == STATE_SOLVED && !mod_solved[t] &&
            game_phase == PHASE_RUNNING && r == round_id) {
            mod_solved[t] = true;
            printf("%s module: SOLVED\n", module_name(t));
        }
    }

    // Reply: the game phase and round number
    packet_t ack = { .type = MSG_ACK, .module_type = 0, .seq = pkt.seq,
                     .state = game_phase,
                     .value = ACK_VALUE(round_id, game_progress) };
    struct pbuf *out = pbuf_alloc(PBUF_TRANSPORT, sizeof(packet_t), PBUF_RAM);
    if (out == NULL) return;              // out of packet memory: the next one will do
    memcpy(out->payload, &ack, sizeof(packet_t));
    udp_sendto(game_pcb, out, addr, port);
    pbuf_free(out);
}

// True when at least one module is connected and every connected module
// has reported STATE_SOLVED for the current round.
// (A module that has been silent for MODULE_TIMEOUT_MS doesn't count.)
static bool all_modules_solved(void) {
    uint32_t now = to_ms_since_boot(get_absolute_time());
    int connected = 0;
    for (int t = 1; t < NUM_MODULE_TYPES; t++) {
        if (t == MOD_FUSE) continue;      // the fuse has no puzzle: never "solved"
        if (mod_last_seen_ms[t] == 0 || now - mod_last_seen_ms[t] > MODULE_TIMEOUT_MS) continue;
        connected++;
        if (!mod_solved[t] || mod_round[t] != round_id) return false;
    }
    return connected > 0;
}

// The bird a connected module wants played in the current round, or BIRD_NONE
static uint8_t requested_bird(void) {
    uint32_t now = to_ms_since_boot(get_absolute_time());
    for (int t = 1; t < NUM_MODULE_TYPES; t++) {
        if (mod_last_seen_ms[t] == 0 || now - mod_last_seen_ms[t] > MODULE_TIMEOUT_MS) continue;
        if (mod_round[t] == round_id && mod_bird[t] != BIRD_NONE) return mod_bird[t];
    }
    return BIRD_NONE;
}

// Open the game port. Call after connectWifi().
static bool start_game_server(void) {
    round_id = (uint16_t)get_rand_32();   // random start, so a module can tell a rebooted
                                          // central's first round apart from an old round
    cyw43_arch_lwip_begin();
    game_pcb = udp_new_ip_type(IPADDR_TYPE_ANY);
    bool ok = game_pcb != NULL && udp_bind(game_pcb, IP_ANY_TYPE, GAME_PORT) == ERR_OK;
    if (ok) udp_recv(game_pcb, on_udp_recv, NULL);
    cyw43_arch_lwip_end();

    if (ok) printf("Listening for modules on UDP port %d\n", GAME_PORT);
    else    printf("Failed to open UDP port %d\n", GAME_PORT);
    return ok;
}

// triggered by button press (reset/start timer)
// Keep this short: it interrupts the display loop, so it only sets flags.
void gpio_callback(uint gpio, uint32_t event_mask) {
    // only our buttons: 20 start/reset, 27 strike, 28 win
    // (GP21/GP22 used to start/stop the bird song; the bird module does that now)
    if (gpio != 20 && gpio != 27 && gpio != 28) return;
    static uint64_t last_us[32];
    uint64_t now = time_us_64();
    if (gpio < 32) {
        if (now - last_us[gpio] < DEBOUNCE_US) return;   // switch bounce
        last_us[gpio] = now;
    }

    if (boot) {
        boot = false;
    } else if (gpio == 20) { // start/reset
        pressed = true;
    } else if (gpio == 27 && !pressed && !won) { // strikes (ignored once the game is won)
        if (strikes < 3) {
            strikes += 1;
            if (strikes < 3) sound_req = SOUND_BUZZER;   // strike 3's explosion is requested in timer()
        }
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
    uint32_t last_beep_left = 0; // "remaining" value of the last minute beep (0 = none yet)
    bool won_active = false;     // game won: clock frozen, LEDs held, waiting for reset

#if AUTO_START_ON_WIFI
    // main() only calls timer() after Wi-Fi connected: start the first round now,
    // as if the start button had been pressed (the boot press is skipped too)
    boot = false;
    pressed = true;
    printf("Auto-start: Wi-Fi connected, starting the countdown\n");
#endif

    while (true) {
        wifi_watch();   // onboard LED on while Wi-Fi is down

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
        // Fuse module's limit switch: start a new game from any state that isn't
        // counting down (idle, exploded, won, or time ran out). Same as pressing
        // start, but it also clears a finished game in one go.
        if (start_request) {
            start_request = false;
            bool counting = running && !exploded && !won_active &&
                            (time_us_64() - t0) / 1000000u < START_SECONDS;
            if (!counting) {
                uint32_t irq = save_and_disable_interrupts();   // the button IRQ also uses these
                exploded = false;
                won_active = false;
                won = false;
                strikes = 0;
                restore_interrupts(irq);
                running = false;
                bird_on = false;
                sound_req = SOUND_STOP_MUSIC;
                gpio_put(14, 0);
                gpio_put(15, 0);
                gpio_put(16, 0);
                pressed = true;                  // the start code below begins the round
            }
        }

        // Press after the explosion or a win: clear the bomb and show the start value again
        if (pressed && (exploded || won_active)) {
            pressed = false;
            exploded = false;
            won_active = false;
            won = false;
            running = false;
            strikes = 0;
            sound_req = SOUND_STOP_MUSIC;
            gpio_put(14, 0);
            gpio_put(15, 0);
            gpio_put(16, 0);
        }

        // Start on a press if idle or finished; ignore presses while counting or exploded
        if (pressed && !exploded) {
            pressed = false;
            if (!running) {
                running = true;                  // idle: start counting
                t0 = time_us_64();
                round_id++;                      // modules see a new round and reset
                printf("Round %u started\n", round_id);
                music_started = false;           // new round: allow sounds to fire once again
                timeout_fired = false;
                last_beep_left = 0;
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

        // How much of the countdown has passed, sent to the modules (the fuse uses it).
        // elapsed_us is frozen after a win or explosion, so the progress freezes too.
        uint64_t prog = elapsed_us * PROGRESS_MAX / ((uint64_t)START_SECONDS * 1000000u);
        game_progress = (uint16_t)(prog > PROGRESS_MAX ? PROGRESS_MAX : prog);

        uint32_t mins = remaining / 60;
        uint32_t secs = remaining % 60;
        if (mins > 99) mins = 99;

        // Strikes reported by modules count the same as the strike button
        static int remote_applied = 0;
        while (remote_applied < remote_strikes) {
            remote_applied++;
            if (running && !exploded && !won_active && remaining > 0) {   // no strikes after a win
                uint32_t irq = save_and_disable_interrupts();   // the button IRQ also changes strikes
                if (strikes < 3) {
                    strikes++;
                    if (strikes < 3) sound_req = SOUND_BUZZER;  // strike 3: explosion fires above
                }
                restore_interrupts(irq);
            }
        }

        // Every connected module solved: the game is won (same as the win button)
        if (running && !exploded && !won_active && !won && remaining > 0 && all_modules_solved()) {
            printf("All modules solved!\n");
            won = true;                          // the win block at the top handles it next pass
        }

        // Game phase sent to the modules in every ACK
        uint8_t phase;
        if (exploded)            phase = PHASE_LOST;   // 3 strikes
        else if (won_active)     phase = PHASE_WON;    // every module solved (or win button)
        else if (!running)       phase = PHASE_IDLE;
        else if (remaining == 0) phase = PHASE_LOST;   // time ran out
        else                     phase = PHASE_RUNNING;
        if (phase != game_phase) {
            static const char *names[] = {"IDLE", "RUNNING", "LOST", "WON"};
            printf("Game phase: %s\n", names[phase]);
            game_phase = phase;
        }

        // Bird song: plays only while the game runs and the bird module asks for it
        uint8_t want_bird = (phase == PHASE_RUNNING) ? requested_bird() : BIRD_NONE;
        bird_choice = want_bird;
        bird_on = (want_bird != BIRD_NONE);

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
#if MINUTE_BEEP
        // Minute beep: once each time the clock reaches a whole minute (not at the start)
        if (running && !exploded && !won_active && remaining > 0 && remaining < START_SECONDS &&
            remaining % 60 == 0 && remaining != last_beep_left) {
            last_beep_left = remaining;
            beep_req = true;
        }
#endif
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
    stdio_init_all();

    gpio_init_mask(SEG_MASK | DIG_MASK);            // all start low (display dark while connecting)
    gpio_set_dir_out_masked(SEG_MASK | DIG_MASK);

    // Wi-Fi first: onboard LED stays on until connected, then goes off
    if (cyw43_arch_init_with_country(WIFI_COUNTRY)) {
        printf("Wi-Fi chip failed to start\n");
        return 1;
    }
    connectWifi(WIFI_SSID, WIFI_PASSWORD, WIFI_AUTH);   // waits here until connected
    if (!start_game_server()) return 1;

    gpio_init(20); // timer reset/start button
    gpio_set_dir(20, GPIO_IN);
    gpio_pull_up(20);

    gpio_init(27); // strikes button
    gpio_set_dir(27, GPIO_IN);
    gpio_pull_up(27);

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
    gpio_set_irq_enabled_with_callback(28, GPIO_IRQ_EDGE_FALL, true, &gpio_callback); // win game
    timer();
}
