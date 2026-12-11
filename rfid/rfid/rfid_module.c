// rfid_module.c
// RFID module with Wi-Fi: put each of the 3 tags on its own reader.
// Built on Aish's rfid.c (same readers, pins, tag UIDs and LEDs).
//
// Hardware (pins set in MFRC522.h, Aish's wiring):
//   Reader 1: spi0  SCK GP18, MOSI GP19, MISO GP16, CS GP17
//   Reader 2: spi1  SCK GP14, MOSI GP15, MISO GP12, CS GP13
//   Reader 3: spi1  (shares SCK/MOSI/MISO with reader 2),  CS GP9
//   All readers' RST: GP20
//   LEDs (GPIO -> resistor -> LED -> GND): reader 1 GP21, reader 2 GP22, reader 3 GP28
//   Onboard LED: Wi-Fi status at boot, then slow blinking while looking for the central
//
// How it plays (while the central's countdown runs):
//   - Correct tag on a reader -> that reader's LED turns on and stays on
//   - Wrong tag on a reader   -> strike (the central counts it)
//   - All 3 readers have had their correct tag -> module solved
//   - A new game clears everything
//
// A tag left on a reader keeps getting read. It's only judged again after it
// has been off that reader for TAG_GONE_MS, so one wrong placement = one strike.

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "MFRC522.h"
#include "protocol.h"
#include "wifi_config.h"     // WIFI_SSID / WIFI_PASSWORD (kept out of Git)

// ---- Testing switch ----------------------------------------------------------
// STANDALONE_MODE 1: play without the central (puzzle active right after Wi-Fi).
// STANDALONE_MODE 0: normal game: readers only count while the central's countdown runs.
#define STANDALONE_MODE 0

// ---- The puzzle --------------------------------------------------------------
#define NUM_READERS 3
// Correct tag for each reader (UIDs from Aish's rfid.c)
static const uint8_t CORRECT_TAG[NUM_READERS][4] = {
    {0xF1, 0xDA, 0x00, 0xA4},   // reader 1
    {0x81, 0x5F, 0x1C, 0xA4},   // reader 2
    {0x20, 0x9B, 0x0F, 0xA4},   // reader 3
    
};
static const uint LED_PINS[NUM_READERS] = {21, 22, 28};

#define TAG_GONE_MS 1500        // a tag not read for this long counts as taken off

// ---- Wi-Fi / network -------------------------------------------------------
#define WIFI_COUNTRY       CYW43_COUNTRY_USA
#define WIFI_AUTH          CYW43_AUTH_WPA2_MIXED_PSK
#define NET_PERIOD_MS      100
#define CENTRAL_TIMEOUT_MS 2000

// ---- What we've heard from the central (written by the receive callback) ----
static struct udp_pcb *net_pcb;
static volatile bool     central_known = false;
static ip_addr_t         central_addr;
static volatile uint8_t  central_phase = PHASE_IDLE;
static volatile uint16_t central_round = 0;
static volatile uint32_t last_reply_ms = 0;

// ---- Our state -------------------------------------------------------------
static MFRC522Ptr_t readers[NUM_READERS];
static bool     game_active = false;
static bool     have_round = false;
static uint16_t my_round = 0;
static int      strikes = 0;                         // this round
static bool     correct[NUM_READERS];                // reader has had its right tag
static uint8_t  last_uid[NUM_READERS][4];            // tag currently on each reader
static bool     tag_present[NUM_READERS];
static uint32_t last_read_ms[NUM_READERS];

// ===========================================================================
// Hardware helpers
// ===========================================================================
static void onboard_led(bool on) {
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

static bool all_correct(void) {
    for (int i = 0; i < NUM_READERS; i++) if (!correct[i]) return false;
    return true;
}

static void readers_init(void) {
    readers[0] = MFRC522_Init(cs_pin_1, spi0);
    readers[1] = MFRC522_Init(cs_pin_2, spi1);
    readers[2] = MFRC522_Init(cs_pin_3, spi1);

    PCD_SPI_Init();                                  // SPI pins, chip selects, reset

    PCD_Init(readers[0], spi0, cs_pin_1);  sleep_ms(1000);
    PCD_Init(readers[1], spi1, cs_pin_2);  sleep_ms(1000);
    PCD_Init(readers[2], spi1, cs_pin_3);  sleep_ms(1000);

    for (int i = 0; i < NUM_READERS; i++) {
        gpio_init(LED_PINS[i]);
        gpio_set_dir(LED_PINS[i], GPIO_OUT);
        gpio_put(LED_PINS[i], 0);
    }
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
    central_phase = pkt.state;
    central_round = ACK_ROUND(pkt.value);
    last_reply_ms = to_ms_since_boot(get_absolute_time());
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

static void send_status(uint8_t seq) {
    uint8_t state = !game_active ? STATE_WAITING
                  : (all_correct() ? STATE_SOLVED : STATE_ACTIVE);
    packet_t pkt = { .type = MSG_STATUS, .module_type = MOD_RFID, .seq = seq,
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
// Puzzle
// ===========================================================================
static void new_round(void) {
    strikes = 0;
    for (int i = 0; i < NUM_READERS; i++) {
        correct[i] = false;
        tag_present[i] = false;      // judge any tag already on a reader again
    }
    printf("Round %u: place each tag on its reader\n", my_round);
}

// Check one reader. A tag is judged when it first appears on the reader.
static void poll_reader(int i, uint32_t now) {
    MFRC522Ptr_t m = readers[i];

    // Tag gone for a while: forget it, so putting it back counts again
    if (tag_present[i] && now - last_read_ms[i] > TAG_GONE_MS) tag_present[i] = false;

    if (!PICC_IsNewCardPresent(m) || !PICC_ReadCardSerial(m)) return;

    bool same_tag = tag_present[i] && memcmp(m->uid.uidByte, last_uid[i], 4) == 0;
    last_read_ms[i] = now;
    if (same_tag) return;                            // still the same tag sitting there

    memcpy(last_uid[i], m->uid.uidByte, 4);
    tag_present[i] = true;
    printf("Reader %d: tag %02x %02x %02x %02x\n", i + 1,
           m->uid.uidByte[0], m->uid.uidByte[1], m->uid.uidByte[2], m->uid.uidByte[3]);

    if (!game_active || correct[i]) return;          // nothing to judge
    if (memcmp(m->uid.uidByte, CORRECT_TAG[i], 4) == 0) {
        correct[i] = true;
        printf("Reader %d: CORRECT%s\n", i + 1, all_correct() ? " - module solved" : "");
    } else {
        strikes++;
        printf("Reader %d: WRONG tag, strike %d\n", i + 1, strikes);
    }
}

// ===========================================================================
// Main
// ===========================================================================
int main(void) {
    stdio_init_all();
    readers_init();

    if (cyw43_arch_init_with_country(WIFI_COUNTRY)) {
        printf("Wi-Fi chip failed to start\n");
        return 1;
    }
    connectWifi(WIFI_SSID, WIFI_PASSWORD, WIFI_AUTH);
    if (!net_init()) return 1;

#if STANDALONE_MODE
    game_active = true;
    have_round = true;
    new_round();
    printf("Standalone mode\n");
#endif

    uint8_t  seq = 0;
    uint32_t last_net_ms = 0;
    bool     onboard_now = false;

    while (true) {
        uint32_t now = to_ms_since_boot(get_absolute_time());

        // 1. Readers
        for (int i = 0; i < NUM_READERS; i++) poll_reader(i, now);

        // 2. Every 100 ms: status to the central
        if (now - last_net_ms >= NET_PERIOD_MS) {
            last_net_ms = now;
            send_status(seq++);
            if (central_known && now - last_reply_ms > CENTRAL_TIMEOUT_MS) {
                printf("Central lost, broadcasting again\n");
                central_known = false;
            }
        }

#if !STANDALONE_MODE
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
#endif

        // 4. LEDs: a reader's LED is on once it has had its correct tag (this round)
        for (int i = 0; i < NUM_READERS; i++) gpio_put(LED_PINS[i], have_round && correct[i]);

        bool want = !central_known && ((now / 500) % 2 == 0);   // searching for the central
        if (want != onboard_now) {
            onboard_led(want);
            onboard_now = want;
        }
    }
}
