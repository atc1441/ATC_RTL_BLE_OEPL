#ifndef _DRAWING_H_
#define _DRAWING_H_

#include <stdint.h>
#include <stdbool.h>

void drawOnOffline(uint8_t state);
void drawImageAtAddress(uint32_t addr, uint8_t lut);

/* ---- what the panel is showing -------------------------------------------
 * The sender of an image knows what it handed over, but not whether that is
 * still on the glass: the tag draws its own status screen over it when it
 * restarts, and an upload from somewhere else replaces it without the first
 * sender hearing anything. Reporting an identifier for the image on the
 * panel lets a receiver notice both and send it again.
 *
 * shown_image_ver holds the eight version bytes out of the slot header of the
 * image that was last drawn - the same bytes the sender knows it as - and is
 * all zero while the panel shows something the tag drew itself.
 *
 * An advertisement has to stay short enough to be worth reading from a
 * passive scan, so eight more bytes do not fit there: the air carries
 * shown_image_crc, a CRC-16/CCITT-FALSE over those eight bytes, and the full
 * value is readable over a connection with BLE_CMD_GET_IMG_VER.
 *
 * The CRC is computed over all eight bytes whatever they are, with nothing
 * reserved and nothing remapped, so "no transferred image on the panel" is
 * simply the CRC of eight zero bytes - the value below. A receiver arrives at
 * the same number by running the version it sent through the same function.
 *
 * A CRC rather than the lowest two bytes of the version: a sender may count
 * its versions up, and versions that count differ exactly in the bytes that
 * truncating throws away. */
#define IMG_CRC_NO_IMAGE 0x313E

extern uint8_t shown_image_ver[8];
extern uint16_t shown_image_crc;

/* ver8 points at the eight version bytes as they are stored in the slot
 * header. shown_image_clear() is for everything the tag draws itself. */
void shown_image_set(const uint8_t *ver8);
void shown_image_clear(void);

/* Poll the EPD BUSY pin.  Returns true once the refresh is complete and
 * epd_sleep() has been called.  Call from a periodic timer (every ~200 ms). */
bool epd_refresh_done(void);

/* True while the EPD is in the middle of a display refresh (BUSY pin HIGH).
 * Read by the DLPS callbacks to decide whether to latch EPD pin states. */
extern volatile bool g_epd_refreshing;

#endif
