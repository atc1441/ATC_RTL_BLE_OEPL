#include "drawing.h"
#include "epd.h"
#include "board.h"
#include "eeprom.h"
#include "peripheral_app.h"
#include "tag_types.h"
#include "zlib/uzlib.h"
#include <string.h>
#include <rtl876x_gpio.h>
#include <rtl876x_rcc.h>
#include <rtl876x_pinmux.h>
#include <rtl876x_aon_wdg.h>
#include <platform_utils.h>
#include <os_sched.h>

uint32_t byteCounter = 0;
volatile bool g_epd_refreshing = false; /* true while EPD BUSY pin is HIGH after 0x20 */

/* ---- zlib decompression --------------------------------------------------- */
#define ZLIB_CACHE_SIZE  512
#define MAX_WINDOW_SIZE  4096

static uint8_t  z_comp_buf[ZLIB_CACHE_SIZE];
static uint8_t  z_row_buf[EPD_ROW_BYTES]; /* one 960px row = 120 bytes */
static uint8_t  z_dict[MAX_WINDOW_SIZE];

static uint32_t z_comp_size;          /* total compressed bytes (after the 4-byte size prefix) */
static uint32_t z_comp_pos;           /* read cursor into the compressed stream */
static uint32_t z_eeprom_base;        /* EEPROM address of the 4-byte size prefix */

/* v2 converted an OEPL row to normal controller order by reversing
 * all bits horizontally. V3 uses that unchanged for the primary bank.
 * A 180-degree software rotation adds a second horizontal reversal:
 * the two operations cancel, so the secondary sends the original row
 * byte order (after normal plane inversion). */
static int zlib_read_cb(struct uzlib_uncomp *data)
{
    uint32_t left = z_comp_size - z_comp_pos;
    if (left == 0) return -1;
    if (left > ZLIB_CACHE_SIZE) left = ZLIB_CACHE_SIZE;
    eepromRead(z_eeprom_base + 4 + z_comp_pos, z_comp_buf, left);
    data->source       = z_comp_buf + 1;
    data->source_limit = z_comp_buf + left;
    z_comp_pos        += left;
    return z_comp_buf[0];
}

/* Decompress one colour plane into two banks, with no full framebuffer. */
static bool decompress_plane_rows(struct uzlib_uncomp *d,
                                   uint32_t n_rows, uint32_t bpr, uint8_t invert, bool red)
{
    if (n_rows != EPD_HEIGHT || bpr != EPD_ROW_BYTES) {
        printf("ZLIB invalid row geometry: %lu x %lu bytes\n", (unsigned long)n_rows, (unsigned long)bpr);
        return false;
    }

    for (uint32_t r = 0; r < n_rows; r++) {
        d->dest       = z_row_buf;
        d->dest_start = z_row_buf;
        d->dest_limit = z_row_buf + bpr;
        int res = uzlib_uncompress(d);
        if (res < TINF_OK) {
            printf("ZLIB plane err %d row %lu\n", res, (unsigned long)r);
            return false;
        }
        if (invert) {
            for (uint32_t i = 0; i < bpr; i++) z_row_buf[i] = ~z_row_buf[i];
        }
        if (!epd_prepare_row(r, red)) epd_reverse_row(z_row_buf);
        epd_stream_data(z_row_buf, bpr);
        byteCounter += bpr;
    }
    return true;
}

/* Populate both 960x384 RAM banks from DATATYPE_IMG_ZLIB. */
static bool draw_zlib(uint32_t addr, const struct EepromImageHeader *eih)
{
    const uint32_t data_base = addr + sizeof(struct EepromImageHeader);
    const uint32_t H   = settings.screen_h;
    const uint32_t bpr = settings.screen_w / 8;

    if (eih->size < 6u) { printf("ZLIB payload too short\n"); return false; }

    uint32_t decomp_size;
    eepromRead(data_base, (uint8_t *)&decomp_size, 4);

    z_comp_size   = eih->size - 4;
    z_comp_pos    = z_comp_size < ZLIB_CACHE_SIZE ? z_comp_size : ZLIB_CACHE_SIZE;
    z_eeprom_base = data_base;
    eepromRead(data_base + 4, z_comp_buf, z_comp_pos);

    struct uzlib_uncomp d;
    d.source         = z_comp_buf;
    d.source_limit   = z_comp_buf + z_comp_pos;
    d.source_read_cb = zlib_read_cb;

    int wbits = uzlib_zlib_parse_header(&d);
    if (wbits < 0) { printf("ZLIB header err %d\n", wbits); return false; }
    uint16_t window = (uint16_t)(0x100u << wbits);
    if (window > MAX_WINDOW_SIZE) { printf("ZLIB window %u > max\n", window); return false; }
    uzlib_uncompress_init(&d, z_dict, window);

    uint8_t hdr_len_byte;
    d.dest = &hdr_len_byte; d.dest_start = &hdr_len_byte; d.dest_limit = &hdr_len_byte + 1;
    if (uzlib_uncompress(&d) < TINF_OK) { printf("ZLIB hdr len err\n"); return false; }

    uint8_t hdr_buf[32];
    if (hdr_len_byte < 6 || hdr_len_byte > sizeof(hdr_buf) + 1) {
        printf("ZLIB invalid header length\n"); return false;
    }
    uint8_t hdr_data_len = hdr_len_byte - 1;
    d.dest = hdr_buf; d.dest_start = hdr_buf; d.dest_limit = hdr_buf + hdr_data_len;
    if (uzlib_uncompress(&d) < TINF_OK) { printf("ZLIB hdr err\n"); return false; }

    uint8_t bpp = hdr_buf[4];
    if (bpp != 1 && bpp != 2) { printf("ZLIB unsupported bpp\n"); return false; }
    printf("ZLIB %ux%u bpp=%u decomp=%lu\n",
           (unsigned)((hdr_buf[1] << 8) | hdr_buf[0]),
           (unsigned)((hdr_buf[3] << 8) | hdr_buf[2]),
           (unsigned)bpp, (unsigned long)decomp_size);

    if (!decompress_plane_rows(&d, H, bpr, /*invert=*/1, false)) return false;

    if (bpp >= 2) {
        if (!decompress_plane_rows(&d, H, bpr, /*invert=*/0, true)) return false;
    } else {
        epd_fill_plane(true, 0x00);
        byteCounter += EPD_BUF_SIZE;
    }
    return true;
}

/* --------------------------------------------------------------------------- */

void drawOnOffline(uint8_t state) { (void)state; }

/* ---- Row-by-row stream into two 960x384 controller banks -------------- */
static bool draw_plane_rows(uint32_t data_base, uint32_t n_rows,
                            uint32_t bytes_per_row, uint8_t invert, bool red)
{
    static uint8_t row_buf[EPD_ROW_BYTES];

    if (n_rows != EPD_HEIGHT || bytes_per_row != EPD_ROW_BYTES) {
        printf("RAW invalid row geometry: %lu x %lu bytes\n", (unsigned long)n_rows, (unsigned long)bytes_per_row);
        return false;
    }

    for (uint32_t r = 0; r < n_rows; r++)
    {
        eepromRead(data_base + r * bytes_per_row, row_buf, bytes_per_row);

        if (invert)
        {
            for (uint32_t i = 0; i < bytes_per_row; i++)
                row_buf[i] = ~row_buf[i];
        }

        if (!epd_prepare_row(r, red)) epd_reverse_row(row_buf);
        epd_stream_data(row_buf, bytes_per_row);
        byteCounter += bytes_per_row;
    }
    return true;
}

/* ---- Main draw entry point ---------------------------------------------- */

/* ---- what the panel is showing, see drawing.h --------------------------- */
uint8_t shown_image_ver[8] = {0};
/* Starts at the value that means "nothing transferred on the panel", which is
 * what a tag that has just started up is showing: its own status screen. A
 * plain 0 here would be a value this code never produces and so one a
 * receiver should never have to interpret. */
uint16_t shown_image_crc = IMG_CRC_NO_IMAGE;

/* CRC-16/CCITT-FALSE: start 0xFFFF, polynomial 0x1021, no reflection and no
 * final xor. Both ends of the air interface run exactly this. */
static uint16_t crc16_ccitt(const uint8_t *p, uint8_t len)
{
    uint16_t crc = 0xFFFF;
    while (len--)
    {
        crc ^= (uint16_t)(*p++) << 8;
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
                                 : (uint16_t)(crc << 1);
    }
    return crc;
}

/* Both of these only record what the panel is about to show - deliberately
 * no more than that.
 *
 * shown_image_set() is called from the draw path between "the image is in the
 * panel's RAM" and "g_epd_refreshing = true", and until that flag is set the
 * DLPS callbacks do not latch the EPD pins. Anything in here that can block,
 * sleep or let another task run would risk the refresh itself, so this stays
 * a leaf: a copy and a CRC over eight bytes.
 *
 * The advertisement is rebuilt where the refresh is found to have finished
 * (the EPD poll in peripheral_app.c), which is both safe and the moment the
 * image is actually on the glass. */
void shown_image_set(const uint8_t *ver8)
{
    memcpy(shown_image_ver, ver8, 8);
    shown_image_crc = crc16_ccitt(shown_image_ver, 8);
}

void shown_image_clear(void)
{
    static const uint8_t none[8] = {0};
    shown_image_set(none);
}

void drawImageAtAddress(uint32_t addr, uint8_t lut)
{
    (void)lut;
    byteCounter = 0;

    eepromPowerUp();

    /* Read header from EEPROM. */
    struct EepromImageHeader eih;
    eepromRead(addr, (uint8_t *)&eih, sizeof(eih));

    const uint32_t data_base = addr + sizeof(struct EepromImageHeader);
    const uint32_t bytes_per_row = settings.screen_w / 8; /* 120 for 960 px */
    const uint32_t H = settings.screen_h;                 /* 768 rows       */
    const uint8_t inv_bw = 1;
    const uint8_t inv_red = 0;

    printf("DRAW addr=0x%lX type=0x%02X size=%lu inv_bw=%d inv_red=%d\n",
           (unsigned long)addr, eih.dataType, (unsigned long)eih.size,
           inv_bw, inv_red);

    if (settings.screen_w != EPD_WIDTH || settings.screen_h != EPD_HEIGHT ||
        (eih.dataType == DATATYPE_IMG_RAW_1BPP && eih.size != EPD_BUF_SIZE) ||
        (eih.dataType == DATATYPE_IMG_RAW_2BPP && eih.size != EPD_BWR_SIZE)) {
        printf("EL122 DRAW: wrong geometry/payload size\n");
        eepromPowerDown();
        return;
    }

    switch (eih.dataType)
    {

    /* ------------------------------------------------------------------ */
    case DATATYPE_IMG_RAW_1BPP:
        printf("DRAW 1bpp %ux%u (dual 960x384 banks)\n",
               settings.screen_w, settings.screen_h);
        epd_board_init();
        if (!epd_init()) { eepromPowerDown(); return; }
        if (!draw_plane_rows(data_base, H, bytes_per_row, inv_bw, false)) { epd_board_sleep(); eepromPowerDown(); return; }
        /* 1bpp has no red plane. */
        epd_fill_plane(true, inv_red ? 0xFF : 0x00);
        byteCounter += EPD_BUF_SIZE;
        break;

    /* ------------------------------------------------------------------ */
    case DATATYPE_IMG_RAW_2BPP:
        printf("DRAW 2bpp %ux%u (dual 960x384 banks)\n",
               settings.screen_w, settings.screen_h);
        epd_board_init();
        if (!epd_init()) { eepromPowerDown(); return; }
        if (!draw_plane_rows(data_base, H, bytes_per_row, inv_bw, false)) { epd_board_sleep(); eepromPowerDown(); return; }
        /* Red plane immediately follows the BW plane. */
        if (!draw_plane_rows(data_base + H * bytes_per_row, H, bytes_per_row, inv_red, true)) { epd_board_sleep(); eepromPowerDown(); return; }
        break;

    /* ------------------------------------------------------------------ */
    case DATATYPE_IMG_ZLIB:
        printf("DRAW ZLIB %ux%u\n", settings.screen_w, settings.screen_h);
        epd_board_init();
        if (!epd_init()) { eepromPowerDown(); return; }
        if (!draw_zlib(addr, &eih)) {
            epd_board_sleep();
            eepromPowerDown();
            return;
        }
        break;

    /* ------------------------------------------------------------------ */
    case DATATYPE_IMG_BMP:
        printf("DRAW BMP not implemented\n");
        eepromPowerDown();
        return;

    default:
        printf("DRAW unknown type 0x%02X\n", eih.dataType);
        eepromPowerDown();
        return;
    }

    /* Flash not needed during the ~25 s EPD refresh — sleep it now. */
    eepromPowerDown();

    /* The DLPS refresh guard blocks DLPS while the panel is physically
     * refreshing.  Restart the 60 s AON watchdog immediately beforehand so
     * the EL122 refresh gets a fresh timeout window. */
    AON_WDG_Restart();

    /* The image is in the panel's RAM and the refresh is about to start, so
     * this is what the glass is going to show. */
    shown_image_set(eih.version);

    /* Trigger refresh — set flag before epd_refresh() so the DLPS check sees it. */
    g_epd_refreshing = true;
    epd_refresh();
    printf("DRAW refresh triggered (%lu bytes sent)\n", (unsigned long)byteCounter);
}

/* Check whether the EPD has finished refreshing (BUSY pin LOW).
 * When done: calls epd_sleep() + epd_board_sleep() and returns true.
 * Returns false while still busy — call again later. */
bool epd_refresh_done(void)
{
    if (GPIO_ReadInputDataBit(GPIO_GetPin(EPD_BUSY_PIN)) != Bit_RESET)
        return false;
    g_epd_refreshing = false;   /* clear before board_sleep so next DLPS skips EPD handling */
    epd_sleep();
    epd_board_sleep();
    printf("DRAW done\n");
    return true;
}
