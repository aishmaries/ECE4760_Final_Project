#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "dhcpserver.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"

#define BOMB_SSID     "bomb_net"
#define BOMB_PASSWORD "defuseme123"   // WPA2 needs at least 8 characters
#define GAME_PORT 4210

static dhcp_server_t dhcp_server;
static struct udp_pcb *game_pcb;

// Runs automatically whenever a UDP message arrives on GAME_PORT.
static void on_udp_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                        const ip_addr_t *addr, u16_t port) {

    // Debug: flip the onboard LED each time a message arrives
    static bool led_on = true;
    led_on = !led_on;
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led_on);
    if (p == NULL) return;

    // Copy the message out of the packet buffer into a normal C string
    char msg[65];
    u16_t len = pbuf_copy_partial(p, msg, sizeof(msg) - 1, 0);
    msg[len] = '\0';
    printf("From %s:%d -> %s\n", ipaddr_ntoa(addr), port, msg);

    // Send the same packet back to whoever sent it (echo)
    udp_sendto(pcb, p, addr, port);

    // We're done with the packet buffer, so give it back to lwIP
    pbuf_free(p);
}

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

    // Open a UDP "socket" on GAME_PORT and tell lwIP which function handles incoming messages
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
        sleep_ms(1000);
    }
}