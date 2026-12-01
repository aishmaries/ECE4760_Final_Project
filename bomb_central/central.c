#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "dhcpserver.h"

#define BOMB_SSID     "bomb_net"
#define BOMB_PASSWORD "defuseme123"   // WPA2 needs at least 8 characters

static dhcp_server_t dhcp_server;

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

    printf("Network '%s' is up at 192.168.4.1\n", BOMB_SSID);
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);   // LED on = network up

    while (true) {
        sleep_ms(1000);
    }
}