/* REVIEW NEEDED */
#ifndef LED_H
#define LED_H

#include <stdint.h>

#ifndef LED_PROBE
#define LED_PROBE 0
#endif

/* Configure the LED pads off. On a panel with EPD_HAS_LED, also publish
 * settings.led_pinout so the advertisement sets CAPABILITY_HAS_LED. */
void led_init(void);

/* 12 bytes, same layout as OEPL struct ledFlash (oepl-proto.h).
 * mode is the LOW nibble of byte 0 (0 = stop, 1 = play). A new pattern
 * replaces the one that is running. */
void led_set_pattern(const uint8_t p[12]);

/* All channels off, timer stopped, deep sleep allowed again. */
void led_stop(void);

#if LED_PROBE
/* Drive one channel as a GPIO output. index: 0 = R, 1 = G, 2 = B.
 * level: 0 = pad LOW, anything else = pad HIGH. The other channels
 * are left as they are. Compile with -DLED_PROBE=1. Not for production. */
void led_probe_drive(uint8_t index, uint8_t level);
#endif

#endif
