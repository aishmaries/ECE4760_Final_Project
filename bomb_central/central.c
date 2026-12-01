// central.c
// Central Pico for the bomb (Step 4).
// - Creates its own Wi-Fi network (access point) called "bomb_net"
// - Runs a DHCP server so modules get 192.168.4.x addresses
// - Listens for module messages over UDP on GAME_PORT
// - Keeps a table of connected modules and removes any that go silent

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "dhcpserver.h"
#include "protocol.h"

#define BOMB_SSID            "bomb_net"
#define BOMB_PASSWORD        "defuseme123"   // WPA2 needs at least 8 characters
#define MAX_MODULES          6
#define HEARTBEAT_TIMEOUT_MS 500             // silent this long = module removed

// One entry per connected module
typedef struct {
    bool      active;
    uint8_t   module_type;
    uint8_t   state;
    ip_addr_t addr;
    u16_t     port;
    uint32_t  last_seen_ms;
} module_entry_t;

static module_entry_t modules[MAX_MODULES];
static dhcp_server_t  dhcp_server;
static struct udp_pcb *game_pcb;

// ---------------------------------------------------------------------------
// Sending
// ---------------------------------------------------------------------------

// Send one packet. Only call this from inside the receive callback,
// because it doesn't take the lwIP lock itself.
static void send_packet_raw(const ip_addr_t *addr, u16_t port, const packet_t *pkt) {
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, sizeof(packet_t), PBUF_RAM);
    if (p == NULL) return;                       // out of packet memory: skip this one
    memcpy(p->payload, pkt, sizeof(packet_t));   // copy our struct into the packet buffer
    udp_sendto(game_pcb, p, addr, port);
    pbuf_free(p);
}

// ---------------------------------------------------------------------------
// Module table
// ---------------------------------------------------------------------------

// Find the module that sent from this address and port, or give it a free slot.
// Returns the slot number, or -1 if all slots are full.
static int find_or_add_module(const ip_addr_t *addr, u16_t port, uint8_t module_type) {
    int free_slot = -1;
    for (int i = 0; i < MAX_MODULES; i++) {
        if (modules[i].active && ip_addr_cmp(&modules[i].addr, addr) && modules[i].port == port) {
            return i;                             // already known
        }
        if (!modules[i].active && free_slot < 0) {
            free_slot = i;                        // remember the first empty slot
        }
    }
    if (free_slot >= 0) {
        modules[free_slot].active = true;
        modules[free_slot].module_type = module_type;
        modules[free_slot].state = STATE_WAITING;
        ip_addr_copy(modules[free_slot].addr, *addr);
        modules[free_slot].port = port;
        printf("Module type %d joined in slot %d\n", module_type, free_slot);
    }
    return free_slot;
}

static int count_active_modules(void) {
    int count = 0;
    for (int i = 0; i < MAX_MODULES; i++) {
        if (modules[i].active) count++;
    }
    return count;
}

// ---------------------------------------------------------------------------
// Receiving (runs in the background Wi-Fi context: keep it short)
// ---------------------------------------------------------------------------

static void on_udp_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                        const ip_addr_t *addr, u16_t port) {
    if (p == NULL) return;

    // Ignore anything that isn't a full packet
    if (p->tot_len < sizeof(packet_t)) {
        printf("Ignored %d-byte message\n", p->tot_len);
        pbuf_free(p);
        return;
    }

    // Copy the bytes into our struct, then free the buffer
    packet_t pkt;
    pbuf_copy_partial(p, &pkt, sizeof(packet_t), 0);
    pbuf_free(p);

    if (pkt.type != MSG_HELLO && pkt.type != MSG_STATUS) {
        printf("Unknown message type %d\n", pkt.type);
        return;   // don't ACK things we don't understand
    }

    // Look up this module in the table, or give it a free slot
    int slot = find_or_add_module(addr, port, pkt.module_type);
    if (slot < 0) {
        printf("No free slot for module type %d\n", pkt.module_type);
        return;
    }

    // Record that we just heard from this module, and its latest state
    modules[slot].last_seen_ms = to_ms_since_boot(get_absolute_time());
    if (pkt.type == MSG_STATUS) {
        modules[slot].state = pkt.state;
    }

    // ACK: same sequence number, plus the module's slot and how many are connected
    packet_t ack = { .type = MSG_ACK, .module_type = 0, .seq = pkt.seq,
                     .state = (uint8_t)slot, .value = (uint32_t)count_active_modules() };
    send_packet_raw(addr, port, &ack);
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------

int main(void) {
    stdio_init_all();
    sleep_ms(2000);   // time to open the serial monitor

    // 1. Wake up the Wi-Fi chip and tell it which country's rules to follow
    if (cyw43_arch_init_with_country(CYW43_COUNTRY_USA)) {
        printf("Wi-Fi chip failed to start\n");
        return 1;
    }

    // 2. Create our own network instead of joining one
    cyw43_arch_enable_ap_mode(BOMB_SSID, BOMB_PASSWORD, CYW43_AUTH_WPA2_AES_PSK);

    // 3. Hand out addresses (192.168.4.x) to anything that joins
    ip_addr_t gateway, netmask;
    IP4_ADDR(ip_2_ip4(&gateway), 192, 168, 4, 1);
    IP4_ADDR(ip_2_ip4(&netmask), 255, 255, 255, 0);
    dhcp_server_init(&dhcp_server, &cyw43_state.netif[CYW43_ITF_AP], &gateway, &netmask);

    // 4. Open a UDP port and tell lwIP which function handles incoming messages
    cyw43_arch_lwip_begin();
    game_pcb = udp_new_ip_type(IPADDR_TYPE_ANY);
    if (game_pcb == NULL || udp_bind(game_pcb, IP_ANY_TYPE, GAME_PORT) != ERR_OK) {
        cyw43_arch_lwip_end();
        printf("Failed to open UDP port %d\n", GAME_PORT);
        return 1;
    }
    udp_recv(game_pcb, on_udp_recv, NULL);
    cyw43_arch_lwip_end();

    printf("Network '%s' is up at 192.168.4.1\n", BOMB_SSID);
    printf("Listening for UDP on port %d\n", GAME_PORT);
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);   // LED on = network up

    while (true) {
        // The receive callback also edits the table, so take the lock first.
        // Read the time AFTER taking the lock, so a heartbeat can't arrive in
        // between and make last_seen_ms later than now.
        cyw43_arch_lwip_begin();
        uint32_t now = to_ms_since_boot(get_absolute_time());
        for (int i = 0; i < MAX_MODULES; i++) {
            if (modules[i].active && now - modules[i].last_seen_ms > HEARTBEAT_TIMEOUT_MS) {
                printf("Module type %d in slot %d timed out\n", modules[i].module_type, i);
                modules[i].active = false;
            }
        }
        cyw43_arch_lwip_end();

        sleep_ms(100);
    }
}