/*
Connections:
Vcc ==> ADC_Vref
VRx ==> ADC2/GP 28
VRy ==> ADC1/GP 27
*/

#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/adc.h"

#define Y_THRESH 100
#define X_THRESH 40



int main() {
    stdio_init_all();

    adc_init();

    adc_gpio_init(28);
    adc_gpio_init(27);
    int x_prev = 0;
    int y_prev = 0;

    while(1) {
        adc_select_input(1);
        int y = adc_read();
        
        
        adc_select_input(2);
        int x = adc_read();
        

        if(!((y_prev - Y_THRESH <= y) && (y <= y_prev + Y_THRESH)) || !((x_prev - X_THRESH <= x) && (x <= x_prev + X_THRESH))){
            printf("x: %d, y: %d", x, y);
            //printf("x_prev: %d, y_prev: %d", x_prev, y_prev);
            x_prev = x;
            y_prev = y;
        }

        
    }

}