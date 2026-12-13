/* REVIEW NEEDED */
/*
 * OEPL LED pattern player for the RTL8752HJL.
 *
 * The 12-byte payload is struct ledFlash from
 * OEPL/Shared_OEPL_Definitions/oepl-proto.h. The access point fills that
 * struct and copies the bytes (web.cpp ledflash, ble_filter.cpp
 * CMD_DO_LEDFLASH). This file uses the same bitfields, so the nibble order
 * follows the compiler, not a hand-drawn byte map:
 *
 *   byte 0: low nibble = mode, high nibble = flashDuration
 *   then three groups of {color, low=flashCount | high=flashSpeed, delay}
 *   then repeats, then one spare byte.
 *
 * The step order is the one in
 * public-repos/Tag_FW_nRF52811-add-pro/.../led.cpp (ledNext / ledSleep):
 * a group is flashCount flashes, one every flashSpeed*100 ms, then
 * delay*100 ms, then the next group. repeats == 255 means until stopped.
 * The nRF test is "++repeat > repeats", so a pattern with repeats = N
 * plays N+1 passes over the three groups (repeats = 0 plays once).
 *
 * There is no PWM on these pads. A channel is on when its RGB332 field is
 * in the top half of its range (R or G >= 4 out of 7, B >= 2 out of 3).
 * The OS tick is 10 ms, so any delay shorter than that is rounded up.
 */

#include "led.h"

#include <stdio.h>
#include <string.h>
#include <os_timer.h>
#include <os_sched.h>
#include "board.h"
#include "panel_config.h"
#include "peripheral_app.h"
#include "app_flags.h"
#if F_BT_DLPS_EN
#include <dlps.h>
#endif
#include <rtl876x_aon_wdg.h>
#include <rtl876x_pinmux.h>

/* Same fields, same order, as struct ledFlash. */
typedef struct {
  uint8_t mode : 4;
  uint8_t flashDuration : 4;
  uint8_t color1;
  uint8_t flashCount1 : 4;
  uint8_t flashSpeed1 : 4;
  uint8_t delay1;
  uint8_t color2;
  uint8_t flashCount2 : 4;
  uint8_t flashSpeed2 : 4;
  uint8_t delay2;
  uint8_t color3;
  uint8_t flashCount3 : 4;
  uint8_t flashSpeed3 : 4;
  uint8_t delay3;
  uint8_t repeats;
  uint8_t spare;
} __attribute__((packed)) led_flash_t;

typedef char led_flash_size_ok[(sizeof(led_flash_t) == 12) ? 1 : -1];

#define LED_REPEAT_FOREVER 255
/* Hard cap on LED pattern duration (1 minute) to protect the battery even when
 * the AP sends a multi-minute preset or repeats == 255. */
#define LED_CAP_MS (60UL * 1000UL)
#define LED_TICK_MS 10U

#if EPD_HAS_LED

static led_flash_t pattern;
static void *led_timer = NULL;
static uint8_t group_i;
static uint8_t flash_i;
static uint8_t repeat_i;
static uint8_t phase_on; /* 1: waiting for the on-time to end */
static uint8_t running;
static uint8_t dlps_held;
static uint64_t started_ms;
static uint8_t in_timer_cb;

static uint8_t pin_of(uint8_t index) {
  if (index == 1)
    return (uint8_t)EPD_LED_G_PIN;
  if (index == 2)
    return (uint8_t)EPD_LED_B_PIN;
  return (uint8_t)EPD_LED_R_PIN;
}

/* The level is latched in the pad (PAD_SW_MODE), not in the GPIO block.
 * In deep sleep the GPIO clock is off, so a GPIO output floats and the LED
 * follows every wake: fast while the CPU is busy at boot, slower once the
 * tag only wakes to advertise. The pad latch keeps the level through sleep.
 * OFF is HIGH when the LED is active low. */
static void channel_level(uint8_t pin, uint8_t on) {
  uint8_t high = (uint8_t)(on ^ (EPD_LED_INVERTED ? 1 : 0));
  Pad_Config(pin, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_NONE, PAD_OUT_ENABLE,
             high ? PAD_OUT_HIGH : PAD_OUT_LOW);
  Pad_OutputControlValue(pin, high ? PAD_OUT_HIGH : PAD_OUT_LOW);
  Pad_ControlSelectValue(pin, PAD_SW_MODE);
}

static void channels_apply(uint8_t color, uint8_t on) {
  uint8_t r = (uint8_t)(((color >> 5) & 0x07) >= 4);
  uint8_t g = (uint8_t)(((color >> 2) & 0x07) >= 4);
  uint8_t b = (uint8_t)((color & 0x03) >= 2);
  if (!on)
    r = g = b = 0;
  channel_level(pin_of(0), r);
  channel_level(pin_of(1), g);
  channel_level(pin_of(2), b);
}

static void channels_off(void) {
  channels_apply(0, 0);
}

static void dlps_hold(void) {
  AON_WDG_Restart();
#if F_BT_DLPS_EN
  if (!dlps_held) {
    lps_mode_set(PLATFORM_ACTIVE);
    dlps_held = 1;
  }
#else
  dlps_held = 1;
#endif
}

static void dlps_release(void) {
  AON_WDG_Restart();
#if F_BT_DLPS_EN
  if (dlps_held)
    lps_mode_set(PLATFORM_DLPS_PFM);
#endif
  dlps_held = 0;
}

static uint8_t group_color(uint8_t g) {
  if (g == 0)
    return pattern.color1;
  if (g == 1)
    return pattern.color2;
  return pattern.color3;
}

static uint8_t group_count(uint8_t g) {
  if (g == 0)
    return pattern.flashCount1;
  if (g == 1)
    return pattern.flashCount2;
  return pattern.flashCount3;
}

static uint32_t group_speed_ms(uint8_t g) {
  uint8_t n = (g == 0) ? pattern.flashSpeed1 : (g == 1) ? pattern.flashSpeed2 : pattern.flashSpeed3;
  uint32_t ms = 100UL * n;
  return ms < LED_TICK_MS ? LED_TICK_MS : ms;
}

static uint32_t group_delay_ms(uint8_t g) {
  uint8_t n = (g == 0) ? pattern.delay1 : (g == 1) ? pattern.delay2 : pattern.delay3;
  return 100UL * n;
}

/* On-time of one flash. Duration 0 is a short blip (nRF uses 0.5 ms;
 * this timer cannot go under one tick). Duration 15 stays on for the
 * whole period. */
static uint32_t flash_on_ms(uint8_t g) {
  uint32_t speed = group_speed_ms(g);
  uint32_t on;
  if (pattern.flashDuration == 0)
    on = 1;
  else if (pattern.flashDuration == 15)
    on = speed;
  else
    on = pattern.flashDuration;
  if (on < LED_TICK_MS)
    on = LED_TICK_MS;
  if (on > speed)
    on = speed;
  return on;
}

static uint32_t at_least_tick(uint32_t ms) {
  return ms < LED_TICK_MS ? LED_TICK_MS : ms;
}

/* True while this group still has a flash to play. Skips empty groups.
 * Returns false when the pattern is finished. */
static uint8_t led_next(void) {
  uint8_t tries;
  for (tries = 0; tries < 4; tries++) {
    if (flash_i < group_count(group_i))
      return 1;
    flash_i = 0;
    group_i++;
    if (group_i == 3) {
      group_i = 0;
      if (pattern.repeats != LED_REPEAT_FOREVER && ++repeat_i > pattern.repeats)
        return 0;
    }
  }
  return 0;
}

static uint8_t cap_hit(void) {
  return (os_sys_time_get() - started_ms) >= LED_CAP_MS;
}

static void arm(uint32_t ms) {
  if (led_timer == NULL)
    return;
  os_timer_restart(&led_timer, at_least_tick(ms));
}

static void led_timer_cb(void *arg) {
  uint32_t on;
  uint32_t gap;
  (void)arg;
  in_timer_cb = 1;
  if (!running) {
    in_timer_cb = 0;
    return;
  }
  /* While dlps_held is set, io_dlps_exit_cb() does not run, so the AON
   * watchdog (~60 s) would reset the chip during long flash patterns unless
   * we feed it on each timer step (max OEPL step <= 27 s). */
  AON_WDG_Restart();
  if (cap_hit()) {
    led_stop();
    in_timer_cb = 0;
    return;
  }
  if (phase_on) {
    on = flash_on_ms(group_i);
    gap = group_speed_ms(group_i);
    gap = (gap > on) ? (gap - on) : 0;
    if ((uint8_t)(flash_i + 1) == group_count(group_i))
      gap += group_delay_ms(group_i);
    channels_off();
    flash_i++;
    phase_on = 0;
    /* Duration 15 fills the period, so the off gap can be 0. The
     * timer still needs one tick; that is the shortest off we can do. */
    arm(gap);
  } else {
    if (!led_next()) {
      led_stop();
      in_timer_cb = 0;
      return;
    }
    channels_apply(group_color(group_i), 1);
    phase_on = 1;
    arm(flash_on_ms(group_i));
  }
  in_timer_cb = 0;
}

static void outputs_init(void) {
  channels_off();
}

void led_init(void) {
  /* Confirm the bitfield layout matches the bytes the handler sends
   * for the default pattern: mode 1, duration 8, white, 3 flashes. */
  led_flash_t sample;
  const uint8_t expect[12] = {0x81, 0xFF, 0x13, 0x00, 0x00, 0x00,
                              0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  memset(&sample, 0, sizeof(sample));
  sample.mode = 1;
  sample.flashDuration = 8;
  sample.color1 = 0xFF;
  sample.flashCount1 = 3;
  sample.flashSpeed1 = 1;
  if (memcmp(&sample, expect, sizeof(expect)) != 0)
    printf("LED: bitfield layout is not the OEPL one\n");

  settings.dynamic_led_pinout.R = EPD_LED_R_PIN;
  settings.dynamic_led_pinout.G = EPD_LED_G_PIN;
  settings.dynamic_led_pinout.B = EPD_LED_B_PIN;
  settings.dynamic_led_pinout.inverted = EPD_LED_INVERTED;
  settings.led_pinout = &settings.dynamic_led_pinout;
  settings.led_available = 1;

  outputs_init();
  if (led_timer == NULL)
    os_timer_create(&led_timer, "led", 0, LED_TICK_MS, false, led_timer_cb);
}

void led_stop(void) {
  running = 0;
  phase_on = 0;
  pattern.mode = 0;
  channels_off();
  if (led_timer != NULL && !in_timer_cb)
    os_timer_stop(&led_timer);
  dlps_release();
}

void led_set_pattern(const uint8_t p[12]) {
  led_flash_t next;
  if (p == NULL) {
    led_stop();
    return;
  }
  memcpy(&next, p, sizeof(next));
  if (next.mode != 1) {
    led_stop();
    return;
  }
  if (led_timer != NULL)
    os_timer_stop(&led_timer);
  pattern = next;
  group_i = 0;
  flash_i = 0;
  repeat_i = 0;
  phase_on = 0;
  started_ms = os_sys_time_get();
  running = 1;
  dlps_hold();
  outputs_init();
  printf("LED: play repeats=%u duration=%u\n", pattern.repeats, pattern.flashDuration);
  /* First step is the same as the end of an off-gap. */
  led_timer_cb(NULL);
}

#if LED_PROBE
void led_probe_drive(uint8_t index, uint8_t level) {
  if (index > 2)
    return;
  /* level is the pad level, not the colour: 0 = LOW, else HIGH. */
  channel_level(pin_of(index), level ? (EPD_LED_INVERTED ? 0 : 1) : (EPD_LED_INVERTED ? 1 : 0));
  printf("LED probe pin index %u level %u\n", index, level ? 1 : 0);
}
#endif

#else /* !EPD_HAS_LED */

void led_init(void) {}

void led_set_pattern(const uint8_t p[12]) {
  (void)p;
}

void led_stop(void) {}

#if LED_PROBE
void led_probe_drive(uint8_t index, uint8_t level) {
  (void)index;
  (void)level;
}
#endif

#endif /* EPD_HAS_LED */
