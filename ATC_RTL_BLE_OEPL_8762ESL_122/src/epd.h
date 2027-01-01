#ifndef _EPD_H_
#define _EPD_H_

#include <stdint.h>
#include <stdbool.h>

/* EL122R2CRN 12.2" BWR panel.
 * The panel has two separate 960x384 RAM banks.
 * Different hardware address modes made the primary half go red.
 * Keep the two known-working modes identical; rotate the secondary
 * half in software by explicit Y-row selection and bit/byte reversal.
 */
#define EPD_WIDTH        960u
#define EPD_HEIGHT       768u
#define EPD_ROW_BYTES    (EPD_WIDTH / 8u)              /* 120 bytes */
#define EPD_BUF_SIZE     (EPD_ROW_BYTES * EPD_HEIGHT)  /* 92160 bytes */

#define EPD_X_LAST       (EPD_WIDTH - 1u)
#define EPD_Y_LAST       (EPD_HEIGHT - 1u)
#define EPD_BWR_SIZE     (2u * EPD_BUF_SIZE)
#define EPD_HW_TYPE      0x2Du

#define EPD_BANK_COUNT   2u
#define EPD_BANK_HEIGHT  (EPD_HEIGHT / EPD_BANK_COUNT)
#define EPD_BANK_Y_LAST  (EPD_BANK_HEIGHT - 1u)
#define EPD_BANK_BYTES   (EPD_ROW_BYTES * EPD_BANK_HEIGHT) /* 46080 bytes */

/* Physical bank 0: primary commands.  Bank 1: secondary commands.
 * First logical half defaults to secondary because v1 was visible on
 * the lower half when the test text is viewed upright without flipping. */
#ifndef EL122_FIRST_BANK
#define EL122_FIRST_BANK 1
#endif
#ifndef EL122_SLAVE_SW_ROTATE
#define EL122_SLAVE_SW_ROTATE 1
#endif
#if (EL122_FIRST_BANK != 0 && EL122_FIRST_BANK != 1) || \
    (EL122_SLAVE_SW_ROTATE != 0 && EL122_SLAVE_SW_ROTATE != 1)
#error EL122 bank/orientation options must be 0 or 1
#endif

static inline uint8_t epd_bank_for_half(uint8_t half) {
    return (uint8_t)(half ^ EL122_FIRST_BANK);
}
static inline uint8_t epd_bank_opcode(uint8_t bank, uint8_t primary) {
    return (uint8_t)(primary | (bank ? 0x80u : 0x00u));
}

void epd_board_init(void);
void epd_board_sleep(void);
bool epd_init(void);
void epd_sleep(void);
void epd_draw_full(void);

/* Low-level command/data helpers. */
void epd_cmd(uint8_t cmd);
void epd_data(uint8_t data);
void epd_write(uint8_t cmd, int n_data, ...);
void epd_stream_data(const uint8_t *buf, uint32_t len);
void epd_stream_const(uint8_t value, uint32_t n);
bool epd_wait_busy(void);

/* Select the logical half, reset that physical bank's address counters,
 * and select BW or red RAM. Send exactly EPD_BANK_BYTES bytes afterwards. */
void epd_begin_plane(uint8_t half, bool red);
/* Prepare the given logical full-image row. Returns true if its
 * horizontal pixel order must also be reversed (180-degree rotation). */
bool epd_prepare_row(uint32_t row, bool red);

static inline bool epd_half_rotated(uint8_t half)
{
    return EL122_SLAVE_SW_ROTATE && epd_bank_for_half(half) == 1;
}

static inline uint16_t epd_ram_row_for_logical_row(uint32_t row)
{
    const uint8_t half = (uint8_t)(row / EPD_BANK_HEIGHT);
    const uint16_t y = (uint16_t)(row % EPD_BANK_HEIGHT);
    return epd_half_rotated(half) ? EPD_BANK_Y_LAST - y : y;
}

static inline uint8_t epd_reverse_bits(uint8_t v)
{
    v = (uint8_t)((v >> 4) | (v << 4));
    v = (uint8_t)(((v & 0xCCu) >> 2) | ((v & 0x33u) << 2));
    return (uint8_t)(((v & 0xAAu) >> 1) | ((v & 0x55u) << 1));
}

/* Reverse a full row, including bit order inside each byte. */
static inline void epd_reverse_row(uint8_t *row)
{
    for (uint32_t i = 0; i < EPD_ROW_BYTES / 2; i++) {
        const uint32_t j = EPD_ROW_BYTES - 1 - i;
        const uint8_t t = row[i];
        row[i] = epd_reverse_bits(row[j]);
        row[j] = epd_reverse_bits(t);
    }
}
void epd_fill_plane(bool red, uint8_t value);
void epd_refresh(void);
void epd_display_white(void);

/* Compatibility API used by drawing.c / older code. */
void EPD_Display_start(uint8_t color);
void EPD_Display_byte(uint8_t data);
void EPD_Display_color_change(uint8_t color);
void EPD_Display_end(void);

#endif /* _EPD_H_ */
