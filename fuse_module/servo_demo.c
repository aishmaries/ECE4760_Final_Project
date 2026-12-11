// servo_demo.c
// Servo test for the fuse module: no Wi-Fi, no limit switch.
// Servo signal on GP15 (through 330 ohm), servo powered from 5 V (VBUS).
//
// Repeats forever:
//   spin one way (SPIN_US) for 2 s  -> onboard LED on
//   stop for 2 s
//   spin the other way (REVERSE_US) for 2 s
//   stop for 2 s
// If it never moves: check 5 V on the red wire, GND shared, signal on GP15.
// If it creeps while "stopped": STOP_US 0 sends no pulses, so it should be still.

#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "pico/cyw43_arch.h"   // only for the onboard LED
#include "pico_servo.h"

#define SERVO_PIN   15
#define STOP_US     0        // no pulses = servo idles
#define SPIN_US     1400     // Aish's setting (should be clockwise)
#define REVERSE_US  1600     // the other direction
#define RUN_MS      2000
#define PAUSE_MS    2000

// Set the servo's pulse width directly in microseconds (20 ms period). (Aish's code)
static void servo_set_pulse_us(uint gpio_pin, uint16_t us) {
    uint slice = pwm_gpio_to_slice_num(gpio_pin);
    uint channel = pwm_gpio_to_channel(gpio_pin);
    uint32_t top = pwm_hw->slice[slice].top;
    uint32_t cc = (uint32_t)us * (top + 1) / 20000;
    pwm_set_chan_level(slice, channel, cc);
    pwm_set_enabled(slice, true);
}

int main(void) {
    stdio_init_all();
    cyw43_arch_init();                 // onboard LED is on the Wi-Fi chip

    int err = servo_enable(SERVO_PIN);
    if (err != 0) printf("servo_enable failed: %d\n", err);
    servo_set_pulse_us(SERVO_PIN, STOP_US);
    sleep_ms(1000);

    while (true) {
        printf("Spin %d us (clockwise?)\n", SPIN_US);
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);
        servo_set_pulse_us(SERVO_PIN, SPIN_US);
        sleep_ms(RUN_MS);

        printf("Stop\n");
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0);
        servo_set_pulse_us(SERVO_PIN, STOP_US);
        sleep_ms(PAUSE_MS);

        printf("Spin %d us (other way)\n", REVERSE_US);
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);
        servo_set_pulse_us(SERVO_PIN, REVERSE_US);
        sleep_ms(RUN_MS);

        printf("Stop\n");
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0);
        servo_set_pulse_us(SERVO_PIN, STOP_US);
        sleep_ms(PAUSE_MS);
    }
}
