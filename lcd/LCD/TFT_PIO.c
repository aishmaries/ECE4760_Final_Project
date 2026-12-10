#include <stdio.h> //The standard C library
#include <stdlib.h> //C stdlib
#include "pico/stdlib.h" //Standard library for Pico
#include <math.h> //The standard math library
#include "hardware/gpio.h" //The hardware GPIO library
#include "pico/time.h" //The pico time library
#include "hardware/irq.h" //The hardware interrupt library
#include "hardware/pwm.h" //The hardware PWM library
#include "hardware/pio.h" //The hardware PIO library
#include "TFTMaster.h" //The TFT Master library
#include "hardware/adc.h"

#define Y_THRESH 100
#define X_THRESH 40


extern const uint8_t pcb_lcd_smaller_map[];


#define IMG_WIDTH  646
#define IMG_HEIGHT 696

int i, j; //The insex variables


void draw_Image(int x0, int y0) {
    for(i = 0; i < ILI9340_TFTWIDTH; i++){
            for(j = 0; j < ILI9340_TFTHEIGHT; j++){
                int k = 2 * ((y0 + i) * IMG_WIDTH + (x0 + j));    
                unsigned short color = pcb_lcd_smaller_map[k]| (pcb_lcd_smaller_map[k + 1] << 8);
                tft_pushColor(color);
            }
    }
}

int main(){ //The program running on core 0
    
    unsigned short col, count = 0; //Variables to store current colour and count
    stdio_init_all(); //Initialize all of the present standard stdio types that are linked into the binary
    tft_init_hw(); //Initialize the hardware for the TFT
    tft_begin(); //Initialize the TFT
    tft_setRotation(1); //Set TFT rotation
    tft_fillScreen(ILI9340_BLACK); //Fill the entire screen with black colour

    //ADC Initialization
    adc_init();

    adc_gpio_init(28);
    adc_gpio_init(27);
    int x_prev = 0;
    int y_prev = 0;

    // Indexes into image array
    int x0 = 0;
    int y0 = 0;
    
    draw_Image(x0, y0);

    while(1) {
        adc_select_input(1);
        int y = adc_read();
        
        adc_select_input(2);
        int x = adc_read();
        
        if(!((y_prev - Y_THRESH <= y) && (y <= y_prev + Y_THRESH)) || !((x_prev - X_THRESH <= x) && (x <= x_prev + X_THRESH))){
            //printf("x: %d, y: %d", x, y);
            //printf("x_prev: %d, y_prev: %d", x_prev, y_prev);
            x_prev = x;
            y_prev = y;
            
            int step_x = (x - 2024) / 100;
            int step_y = (y - 2024) / 100;
            
            x0 -= step_x; // subtract so the view moves the same way as the joystick
            y0 -= step_y;

            if(x0 > IMG_WIDTH - 320) {
                x0 = IMG_WIDTH - 320;
            } else if(x0 < 0) {
                x0 = 0;
            }
            if(y0 > IMG_HEIGHT - 240) {
                y0 = IMG_HEIGHT - 240;
            } else if(y0 < 0){
                y0 = 0;
            }
        }
        //tft_setAddrWindow(0, 0, 319, 239);
        draw_Image(x0, y0);


    }

}
