// fuse.c
// Fuse module: a limit switch starts the game, and a servo "burns" the fuse.
// - Limit switch on GP14 (NO -> GP14, COM -> GND, internal pull-up): pressed = 0
// - Continuous-rotation servo signal on GP15 (through 330 ohm), powered from 5 V
// - Onboard LED: Wi-Fi status at boot, then slow blinking while it looks for the central
//
// What it does:
//   1. Joins the phone hotspot and finds the central (same as the Morse module).
//   2. Limit switch hit -> sends MSG_START, and the central starts the countdown
//      (works from idle, and also after a game has ended).
//   3. While the countdown runs, the servo turns clockwise in short bursts, spread
//      evenly over the game, so the gear makes about 340 degrees by the time the
//      timer reaches zero. The central sends how much of the countdown has passed
//      in every reply, so the fuse stays in step with the timer whatever its length.
//   4. When the game ends (won or lost), the bursts stop: the fuse stays where it is.
//      Turn it back by hand before the next game.
//
// Servo control is Aish's method from servo/servo.c: the servo has no position
// sensor, so it spins for BURST_MS at a time, NUM_STEPS times per game. The total
// angle depends on those two numbers: tune them with Aish's calibration mode.

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "pico/cyw43_arch.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "protocol.h"
#include "wifi_config.h"     // WIFI_SSID / WIFI_PASSWORD (kept out of Git)
#include "pico_servo.h"

// ---- Testing switch ----------------------------------------------------------
// STANDALONE_MODE 1: no central needed. Hitting the limit switch starts a local
//                    game of STANDALONE_GAME_SECONDS: the servo burns the fuse
//                    over that time, then stops. Onboard LED on while burning.
//                    Hit the switch again after it finishes for another run.
// STANDALONE_MODE 0: normal game: the switch asks the central to start, and the
//                    fuse follows the central's countdown.
#define STANDALONE_MODE          0
#define STANDALONE_GAME_SECONDS  GAME_SECONDS   // same length as the central (protocol.h)

// ---- Pins ------------------------------------------------------------------
#define SWITCH_PIN  14        // limit switch (physical pin 19)
#define SERVO_PIN   15        // servo signal (physical pin 20), same as Aish's servo.c

// ---- Servo settings (from Aish's servo/servo.c) ----------------------------
#define STOP_US     0         // 0 = no pulses (servo idles)
#define SPIN_US     1400      // speed + direction (Aish's setting = clockwise)
#define BURST_MS    32        // how long the servo spins on each step
#define NUM_STEPS   15        // steps over the whole game: together they should
                              // make about 340 degrees of the gear (tune this)

// ---- Wi-Fi / network -------------------------------------------------------
#define WIFI_COUNTRY       CYW43_COUNTRY_USA
#define WIFI_AUTH          CYW43_AUTH_WPA2_MIXED_PSK
#define NET_PERIOD_MS      100    // send a packet to the central every 100 ms
#define CENTRAL_TIMEOUT_MS 2000   // no reply this long = central lost
#define START_RETRY_MS     2000   // keep asking the central to start for up to 2 s

#define LOOP_MS          10       // main loop period
#define DEBOUNCE_READS   3        // switch must read the same 3 times in a row (30 ms)

// ---- What we've heard from the central (written by the receive callback) ----
static struct udp_pcb *net_pcb;
static volatile bool     central_known = false;
static ip_addr_t         central_addr;
static volatile uint8_t  central_phase = PHASE_IDLE;
static volatile uint16_t central_round = 0;
static volatile uint16_t central_progress = 0;   // 0..PROGRESS_MAX of the countdown passed
static volatile uint32_t last_reply_ms = 0;

// ---- Our state -------------------------------------------------------------
static bool     have_round = false;   // have we burned a fuse for any round yet?
static uint16_t my_round = 0;         // the central's round we're burning for
static int      steps_done = 0;       // bursts done this round

// ===========================================================================
// Hardware helpers
// ===========================================================================
static void onboard_led(bool on) {
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

// Set the servo's pulse width directly in microseconds (20 ms period). (Aish's code)
static void servo_set_pulse_us(uint gpio_pin, uint16_t us) {
    uint slice = pwm_gpio_to_slice_num(gpio_pin);
    uint channel = pwm_gpio_to_channel(gpio_pin);
    uint32_t top = pwm_hw->slice[slice].top;
    uint32_t cc = (uint32_t)us * (top + 1) / 20000;

    pwm_set_chan_level(slice, channel, cc);
    pwm_set_enabled(slice, true);
}

// One step of the fuse: spin for BURST_MS, then stop
static void servo_burst(void) {
    servo_set_pulse_us(SERVO_PIN, SPIN_US);
    sleep_ms(BURST_MS);
    servo_set_pulse_us(SERVO_PIN, STOP_US);
}

// ===========================================================================
// Wi-Fi (same as the Morse module)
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

// Runs in the background Wi-Fi interrupt: only copy the reply into variables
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

// Send MSG_STATUS or MSG_START: to the central if we know it, otherwise broadcast
static void send_packet(uint8_t type, uint8_t seq) {
    packet_t pkt = { .type = type, .module_type = MOD_FUSE, .seq = seq,
                     .state = STATE_ACTIVE,                  // the fuse is never "solved"
                     .value = STATUS_VALUE(my_round, 0) };   // and never gets strikes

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
// Main
// ===========================================================================
int main(void) {
    stdio_init_all();

    // Limit switch: input with pull-up, pressed pulls it to GND
    gpio_init(SWITCH_PIN);
    gpio_set_dir(SWITCH_PIN, GPIO_IN);
    gpio_pull_up(SWITCH_PIN);

    // Servo: 50 Hz PWM, start stopped
    int err = servo_enable(SERVO_PIN);
    if (err != 0) printf("servo_enable failed: %d\n", err);
    servo_set_pulse_us(SERVO_PIN, STOP_US);

    if (cyw43_arch_init_with_country(WIFI_COUNTRY)) {
        printf("Wi-Fi chip failed to start\n");
        return 1;
    }
    connectWifi(WIFI_SSID, WIFI_PASSWORD, WIFI_AUTH);   // waits here until connected
    if (!net_init()) return 1;

    uint8_t  seq = 0;
    uint32_t last_net_ms = 0;
    uint32_t start_until_ms = 0;      // send MSG_START until this time (0 = not asking)
    bool     sw_raw_last = false;     // switch debounce
    int      sw_same = 0;
    bool     sw_pressed = false;      // debounced switch state
    bool     led_now = false;
#if STANDALONE_MODE
    bool     local_running = false;   // standalone: our own countdown
    uint32_t local_t0 = 0;
    printf("Standalone mode: hit the limit switch to burn the fuse (%d s)\n",
           STANDALONE_GAME_SECONDS);
#endif

    while (true) {
        uint32_t now = to_ms_since_boot(get_absolute_time());

        // 1. Limit switch (debounced): on the press, ask the central to start
        bool raw = !gpio_get(SWITCH_PIN);           // pulled up: pressed reads 0
        sw_same = (raw == sw_raw_last) ? sw_same + 1 : 0;
        sw_raw_last = raw;
        if (sw_same >= DEBOUNCE_READS && raw != sw_pressed) {
            sw_pressed = raw;
            if (sw_pressed) {
                printf("Limit switch hit\n");
#if STANDALONE_MODE
                if (!local_running) {             // start a local game
                    local_running = true;
                    local_t0 = now;
                    steps_done = 0;
                    printf("Fuse lit (standalone)\n");
                }
#else
                if (central_phase != PHASE_RUNNING) start_until_ms = now + START_RETRY_MS;
#endif
            }
        }

        // 2. Every 100 ms: send START (while asking) or STATUS
        if (now - last_net_ms >= NET_PERIOD_MS) {
            last_net_ms = now;
            bool asking = start_until_ms != 0 && (int32_t)(start_until_ms - now) > 0 &&
                          central_phase != PHASE_RUNNING;
            if (!asking) start_until_ms = 0;
            send_packet(asking ? MSG_START : MSG_STATUS, seq++);

            if (central_known && now - last_reply_ms > CENTRAL_TIMEOUT_MS) {
                printf("Central lost, broadcasting again\n");
                central_known = false;
            }
        }

#if STANDALONE_MODE
        // 3+4. Standalone: our own countdown sets the progress
        if (local_running) {
            uint64_t prog = (uint64_t)(now - local_t0) * PROGRESS_MAX /
                            ((uint64_t)STANDALONE_GAME_SECONDS * 1000u);
            if (prog >= PROGRESS_MAX) {
                local_running = false;            // time's up: the fuse stops
                printf("Fuse finished (standalone)\n");
            } else {
                int target = (int)(prog * NUM_STEPS / (PROGRESS_MAX + 1u)) + 1;
                if (target > NUM_STEPS) target = NUM_STEPS;
                if (steps_done < target) {
                    servo_burst();
                    steps_done++;
                    printf("Step %d/%d\n", steps_done, NUM_STEPS);
                }
            }
        }
        bool want = local_running;               // LED on while the fuse is burning
#else
        // 3. Follow the central's game
        bool running = central_known && central_phase == PHASE_RUNNING;
        if (running && (!have_round || central_round != my_round)) {
            my_round = central_round;            // new game: the fuse is lit
            have_round = true;
            steps_done = 0;
            start_until_ms = 0;
            printf("Round %u: fuse lit\n", my_round);
        }

        // 4. Burn the fuse: step k (0..NUM_STEPS-1) is due once k/NUM_STEPS of the
        //    countdown has passed (first step right at the start, like Aish's code).
        //    When the game ends (won / lost / idle), no more steps: the fuse stops.
        if (running && have_round && central_round == my_round) {
            int target = (int)((uint32_t)central_progress * NUM_STEPS / (PROGRESS_MAX + 1u)) + 1;
            if (target > NUM_STEPS) target = NUM_STEPS;
            if (steps_done < target) {
                servo_burst();
                steps_done++;
                printf("Step %d/%d\n", steps_done, NUM_STEPS);
            }
        }

        // 5. Onboard LED: slow blink while looking for the central, off once found
        bool want = !central_known && ((now / 500) % 2 == 0);
#endif
        if (want != led_now) {               // only talk to the Wi-Fi chip when it changes
            onboard_led(want);
            led_now = want;
        }

        sleep_ms(LOOP_MS);
    }
}
