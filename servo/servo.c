#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "pico_servo.h"

// ---------------- Settings to adjust ----------------
#define SERVO_PIN      15        // GPIO connected to the servo's signal (white) wire

#define STOP_US        1500      // pulse width where the servo stands still (tune 1480-1520)
#define SPIN_US        1490      // spin speed: closer to 1500 = slower (1300 = full speed CW,
                                 // 1700 = full speed CCW). Use 1600 to spin the other way.

#define ONE_REV_MS     7900      // MEASURE THIS: ms of continuous spinning at SPIN_US for
                                 // ONE full turn of the large gear (see calibration mode)

#define TOTAL_MS       300000    // 5 minutes for the full rotation
#define NUM_STEPS      60        // number of bursts (60 -> one burst every 5 s)

#define CALIBRATE      1         // 1 = calibration mode, 0 = 5-minute fuse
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

// Turn the large gear once over TOTAL_MS, in NUM_STEPS short bursts.
static void run_fuse(void) {
    const uint32_t burst_ms    = ONE_REV_MS / NUM_STEPS;   // spin time per step
    const uint32_t interval_ms = TOTAL_MS / NUM_STEPS;     // time between step starts

    printf("Fuse: %d steps, %lu ms burst every %lu ms\n",
           NUM_STEPS, (unsigned long)burst_ms, (unsigned long)interval_ms);

    absolute_time_t next = get_absolute_time();
    for (int step = 0; step < NUM_STEPS; step++) {
        servo_set_pulse_us(SERVO_PIN, SPIN_US);
        sleep_ms(burst_ms);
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
    sleep_ms(4000);
    
#else
    run_fuse();
    while (true) { sleep_ms(1000); }   // stay stopped afterwards
#endif
}
