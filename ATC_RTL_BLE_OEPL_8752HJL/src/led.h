#ifndef LED_H
#define LED_H

#include <stdint.h>

/* Configure the LED pads off. On a panel with EPD_HAS_LED, also publish
 * settings.led_pinout so the advertisement sets CAPABILITY_HAS_LED. */
void led_init(void);

/* 12 bytes, same layout as OEPL struct ledFlash (oepl-proto.h).
 * mode is the LOW nibble of byte 0 (0 = stop, 1 = play). A new pattern
 * replaces the one that is running. */
void led_set_pattern(const uint8_t p[12]);

/* All channels off, timer stopped, deep sleep allowed again. */
void led_stop(void);

#endif
