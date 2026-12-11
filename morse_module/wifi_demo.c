#include "pico/stdlib.h"

int main(void) {
    gpio_init(17);
    gpio_set_dir(17, GPIO_OUT);
    while (true) {
        gpio_put(17, 1); sleep_ms(500);   // on
        gpio_put(17, 0); sleep_ms(500);   // off
    }
}