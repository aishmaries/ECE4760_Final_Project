#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "pico_servo.h"

// ---------------- Settings to adjust ----------------
#define SERVO_PIN      15        // GPIO connected to the servo's signal (white) wire

#define STOP_US        0         // 0 = no pulses (servo idles). Or a pulse width where it stands still.
#define SPIN_US        1400      // spin speed/direction

#define ONE_REV_MS     1100      // calibration only: ms of continuous spinning for ONE full
                                 // turn of the large gear

#define BURST_MS       32        // how long the servo spins on EACH step // 33
#define NUM_STEPS      15        // how many steps in total //14 ends 30s early but full rot
#define TOTAL_MS       600000    // total fuse time (5 minutes); steps are spread evenly over it

#define CALIBRATE      0         // 1 = calibration mode, 0 = fuse mode
// ----------------------------------------------------

// Set the servo's pulse width directly in microseconds (20 ms period).
static void servo_set_pulse_us(uint gpio_pin, uint16_t us) {
    uint slice = pwm_gpio_to_slice_num(gpio_pin);
    uint channel = pwm_gpio_to_channel(gpio_pin);
    uint32_t top = pwm_hw->slice[slice].top;
    uint32_t cc = (uint32_t)us * (top + 1) / 20000;

    pwm_set_chan_level(slice, channel, cc);
    pwm_set_enabled(slice, true);
}

// Spin continuously for ONE_REV_MS, so you can check it makes exactly one turn.
static void calibrate_one_rev(void) {
    printf("Calibration: spinning %d ms\n", ONE_REV_MS);
    servo_set_pulse_us(SERVO_PIN, SPIN_US);
    sleep_ms(ONE_REV_MS);
    servo_set_pulse_us(SERVO_PIN, STOP_US);
    printf("Stopped. Under a full turn? Increase ONE_REV_MS. Over? Decrease it.\n");
}

// NUM_STEPS bursts of BURST_MS each, spread evenly over TOTAL_MS.
static void run_fuse(void) {
    const uint32_t interval_ms = TOTAL_MS / NUM_STEPS;     // time between step starts

    printf("Fuse: %d steps, %d ms burst every %lu ms\n",
           NUM_STEPS, BURST_MS, (unsigned long)interval_ms);

    absolute_time_t next = get_absolute_time();
    for (int step = 0; step < NUM_STEPS; step++) {
        servo_set_pulse_us(SERVO_PIN, SPIN_US);
        sleep_ms(BURST_MS);
        servo_set_pulse_us(SERVO_PIN, STOP_US);

        printf("Step %d/%d\n", step + 1, NUM_STEPS);

        // Wait until the next step time (keeps total time accurate)
        next = delayed_by_ms(next, interval_ms);
        sleep_until(next);
    }
    printf("Fuse finished\n");
}

int main(void) {
    stdio_init_all();
    sleep_ms(2000);   // time to open the serial monitor

    int err = servo_enable(SERVO_PIN);
    if (err != 0) {
        printf("servo_enable failed: %d\n", err);
        while (true) { sleep_ms(1000); }
    }

    servo_set_pulse_us(SERVO_PIN, STOP_US);
    sleep_ms(1000);

#if CALIBRATE

    calibrate_one_rev();

    
#else
    run_fuse();
#endif

    while (true) { sleep_ms(1000); }   // stay stopped afterwards
}