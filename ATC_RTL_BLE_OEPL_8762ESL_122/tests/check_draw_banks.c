/* Host-only test of the actual drawing.c with mocked flash and EPD.
 * Links the repository uzlib implementation and system zlib solely to
 * make test fixtures. No RTL registers or physical hardware are accessed. */
#undef printf
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#ifdef HAVE_ZLIB
#include <zlib.h>
#endif
#include "epd.h"
#include "eeprom.h"
#include "drawing.h"
#include "tag_types.h"
#include "peripheral_app.h"
#undef printf

static uint8_t flash[EL122_IMG_SLOT_SIZE];
static uint8_t payload[EPD_BWR_SIZE];
static uint8_t received[2][2][EPD_BANK_BYTES];
static unsigned begin_count, current_half, current_plane;
static size_t pos;
static size_t write_pos;
static bool row_prepared;
static unsigned row_addresses[2][2][EPD_BANK_HEIGHT];
static bool refreshed;
settings_struct settings = {
    .screen_w = EPD_WIDTH,
    .screen_h = EPD_HEIGHT
};

int uart_printf(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int n = vprintf(fmt, ap); va_end(ap); return n;
}
void eepromPowerUp(void) {}
void eepromPowerDown(void) {}
void eepromRead(uint32_t addr, uint8_t *dst, uint32_t len) {
    assert((uint64_t)addr + len <= sizeof(flash));
    memcpy(dst, flash + addr, len);
}
void epd_board_init(void) {}
bool epd_init(void) { return true; }
void epd_board_sleep(void) {}
void epd_sleep(void) {}
void AON_WDG_Restart(void) {}
void epd_begin_plane(uint8_t half, bool red) {
    if (begin_count) assert(pos == EPD_BANK_BYTES);
    assert(half == (begin_count % 2));
    assert(red == (begin_count >= 2));
    assert(begin_count < 4);
    current_half = half; current_plane = red; pos = 0; write_pos = 0; row_prepared = false; begin_count++;
}
bool epd_prepare_row(uint32_t row, bool red) {
    unsigned half = row / EPD_BANK_HEIGHT;
    unsigned local = row % EPD_BANK_HEIGHT;
    if (!local) epd_begin_plane(half, red);
    assert(current_half == half && current_plane == red);
    assert(pos == local*EPD_ROW_BYTES);
    const unsigned y = epd_ram_row_for_logical_row(row);
    assert(y < EPD_BANK_HEIGHT);
    assert(++row_addresses[red][half][y] == 1);
    write_pos = y*EPD_ROW_BYTES;
    row_prepared = true;
    return epd_half_rotated(half);
}

void epd_stream_data(const uint8_t *buf, uint32_t len) {
    assert(begin_count && row_prepared && len == EPD_ROW_BYTES);
    assert(pos + len <= EPD_BANK_BYTES && write_pos + len <= EPD_BANK_BYTES);
    memcpy(received[current_plane][current_half] + write_pos, buf, len);
    pos += len;
    row_prepared = false;
}
void epd_stream_const(uint8_t value, uint32_t len) {
    assert(begin_count && pos + len <= EPD_BANK_BYTES);
    memset(received[current_plane][current_half] + pos, value, len);
    pos += len;
}
void epd_fill_plane(bool red, uint8_t value) {
    for (uint8_t h = 0; h < EPD_BANK_COUNT; h++) {
        epd_begin_plane(h, red);
        epd_stream_const(value, EPD_BANK_BYTES);
        for (unsigned y=0;y<EPD_BANK_HEIGHT;y++) row_addresses[red][h][y]++;
    }
}
/* Only reached through epd_refresh_done(), which this test never calls - but
 * an older host linker keeps the section and wants the symbol anyway. */
uint32_t GPIO_GetPin(uint8_t pin_num) { (void)pin_num; return 0; }
void epd_refresh(void) {
    assert(begin_count == 4 && pos == EPD_BANK_BYTES);
    refreshed = true;
}

static uint8_t bitreverse(uint8_t v) {
    uint8_t r = 0;
    for (unsigned i = 0; i < 8; i++) r |= (uint8_t)(((v >> i) & 1u) << (7-i));
    return r;
}

static void check_received(unsigned bpp) {
    assert(refreshed && begin_count == 4);
    for (unsigned plane = 0; plane < 2; plane++)
        for (unsigned half = 0; half < 2; half++)
            for (unsigned row = 0; row < EPD_BANK_HEIGHT; row++)
                for (unsigned col = 0; col < EPD_ROW_BYTES; col++) {
                    uint8_t expected = 0;
                    if (plane < bpp) {
                        const bool rotated = epd_half_rotated(half);
                        const unsigned source_row = rotated ? EPD_BANK_HEIGHT - 1 - row : row;
                        const unsigned source_col = rotated ? col : EPD_ROW_BYTES - 1 - col;
                        size_t off = plane*EPD_BUF_SIZE +
                          (half*EPD_BANK_HEIGHT + source_row)*EPD_ROW_BYTES + source_col;
                        uint8_t v = payload[off];
                        v = plane ? v : (uint8_t)~v;
                        expected = rotated ? v : bitreverse(v);
                    }
                    assert(row_addresses[plane][half][row] == 1);
                    assert(received[plane][half][row*EPD_ROW_BYTES + col] == expected);
                }
}

static void run_image(uint8_t datatype, unsigned bpp) {
    memset(received, 0xCC, sizeof(received)); memset(flash, 0xFF, sizeof(flash));
    memset(row_addresses, 0, sizeof(row_addresses));
    begin_count = 0; pos = 0; refreshed = false; g_epd_refreshing = false;
    struct EepromImageHeader h = {0}; h.version[0] = 9; h.dataType = datatype;
    if (datatype == DATATYPE_IMG_ZLIB) {
#ifdef HAVE_ZLIB
        static uint8_t input[6 + EPD_BWR_SIZE];
        input[0] = 6;
        input[1] = (uint8_t)EPD_WIDTH; input[2] = EPD_WIDTH >> 8;
        input[3] = (uint8_t)EPD_HEIGHT; input[4] = EPD_HEIGHT >> 8; input[5] = bpp;
        memcpy(input + 6, payload, bpp*EPD_BUF_SIZE);
        uint32_t uncompressed = 6 + bpp*EPD_BUF_SIZE;
        uint8_t *dst = flash + sizeof(h);
        dst[0] = uncompressed; dst[1] = uncompressed >> 8;
        dst[2] = uncompressed >> 16; dst[3] = uncompressed >> 24;
        z_stream z = {0};
        assert(deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 12, 8, Z_DEFAULT_STRATEGY) == Z_OK);
        z.next_in = input; z.avail_in = uncompressed;
        z.next_out = dst+4; z.avail_out = sizeof(flash) - sizeof(h) - 4;
        assert(deflate(&z, Z_FINISH) == Z_STREAM_END);
        h.size = 4 + z.total_out; assert(deflateEnd(&z) == Z_OK);
#else
        (void)bpp;
        assert(0 && "compressed case needs host zlib");
#endif
    } else {
        h.size = bpp*EPD_BUF_SIZE;
        memcpy(flash + sizeof(h), payload, h.size);
    }
    memcpy(flash, &h, sizeof(h));
    drawImageAtAddress(0, 0);
    check_received(bpp);
    printf("PASS: type=0x%02X bpp=%u four 46080-byte banks, software rotation and every pixel byte matched\n",
           datatype, bpp);
}

int main(void) {
    /* Vary rows, halves and columns so swap/reversal/overrun are detectable. */
    for (unsigned plane=0;plane<2;plane++)
        for (unsigned row=0;row<EPD_HEIGHT;row++)
            for (unsigned col=0;col<EPD_ROW_BYTES;col++)
                payload[plane*EPD_BUF_SIZE + row*EPD_ROW_BYTES+col] =
                    (uint8_t)((row*7u + (row>>8)*19u + col*3u + plane*51u) ^ (col>>2));
    run_image(DATATYPE_IMG_RAW_1BPP, 1);
    run_image(DATATYPE_IMG_RAW_2BPP, 2);
#ifdef HAVE_ZLIB
    run_image(DATATYPE_IMG_ZLIB, 1);
    run_image(DATATYPE_IMG_ZLIB, 2);
#else
    printf("SKIP: no host zlib headers, compressed cases not checked here\n");
#endif
    return 0;
}
