#include <stdio.h>
#include "pico/stdlib.h"

// receive correct color (0-3) from central pico - wifi stuff here
// 0 - red
// 1 - yellow 
// 2 - blue
// 3 - brown


volatile int color = 0; // this should come from the pico 0 is a hardcoded value

void gpio_callback(uint gpio, uint32_t event_mask) {
    if (gpio == color) {
        // correct - green led lights up
        gpio_put(17, 1);
    } else {
        gpio_put(17, 0);
    }
}

int main()
{
    stdio_init_all();


    gpio_init(0); // switch 0
    gpio_set_dir(0, GPIO_IN);
    gpio_pull_up(0);

    gpio_init(1); // switch 1
    gpio_set_dir(1, GPIO_IN);
    gpio_pull_up(1);

    gpio_init(2); // switch 2
    gpio_set_dir(2, GPIO_IN);
    gpio_pull_up(2);

    gpio_init(3); // switch 3
    gpio_set_dir(3, GPIO_IN);
    gpio_pull_up(3);
    
    gpio_init(17);
    gpio_set_dir(17, GPIO_OUT);
    gpio_put(17, 0);

    gpio_set_irq_enabled_with_callback(0, GPIO_IRQ_EDGE_FALL, true, &gpio_callback);
    gpio_set_irq_enabled_with_callback(1, GPIO_IRQ_EDGE_FALL, true, &gpio_callback);
    gpio_set_irq_enabled_with_callback(2, GPIO_IRQ_EDGE_FALL, true, &gpio_callback);
    gpio_set_irq_enabled_with_callback(3, GPIO_IRQ_EDGE_FALL, true, &gpio_callback);

    while(true){} 
}
