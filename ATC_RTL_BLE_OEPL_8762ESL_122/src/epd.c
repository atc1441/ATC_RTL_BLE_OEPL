#include "epd.h"
#include "board.h"
#include "log_uart.h"
#include <rtl876x_gpio.h>
#include <rtl876x_rcc.h>
#include <rtl876x_pinmux.h>
#include <platform_utils.h>
#include <os_sched.h>

/* -------------------------------------------------------------------------
 * EL122R2CRN low-level bus
 * -------------------------------------------------------------------------
 * Inherited from the EL097R2CRN port: same pin mapping, same BUSY polarity,
 * same software SPI and the same power/refresh sequence.
 *
 * Pin mapping:
 *   P0_0 RST
 *   P0_1 D/C
 *   P0_2 CS
 *   P0_4 CLK
 *   P0_5 EPD power enable (HIGH = on)
 *   P0_6 SDIO/MOSI (output is sufficient for normal drawing)
 *   P3_2 BS/interface select (LOW = SPI)
 *   P3_3 BUSY (HIGH = busy)
 * ------------------------------------------------------------------------- */

static void spi_write_byte(uint8_t byte)
{
    for (int i = 7; i >= 0; i--)
    {
        GPIO_ResetBits(GPIO_GetPin(EPD_CLK_PIN));
        if (byte & (1u << i))
            GPIO_SetBits(GPIO_GetPin(EPD_MOSI_PIN));
        else
            GPIO_ResetBits(GPIO_GetPin(EPD_MOSI_PIN));
        GPIO_SetBits(GPIO_GetPin(EPD_CLK_PIN));
    }
    GPIO_ResetBits(GPIO_GetPin(EPD_CLK_PIN));
}

void epd_cmd(uint8_t cmd)
{
    GPIO_ResetBits(GPIO_GetPin(EPD_DC_PIN));
    GPIO_ResetBits(GPIO_GetPin(EPD_CS_PIN));
    spi_write_byte(cmd);
    GPIO_SetBits(GPIO_GetPin(EPD_CS_PIN));
}

void epd_data(uint8_t data)
{
    GPIO_SetBits(GPIO_GetPin(EPD_DC_PIN));
    GPIO_ResetBits(GPIO_GetPin(EPD_CS_PIN));
    spi_write_byte(data);
    GPIO_SetBits(GPIO_GetPin(EPD_CS_PIN));
}

void epd_write(uint8_t cmd, int n_data, ...)
{
    GPIO_ResetBits(GPIO_GetPin(EPD_DC_PIN));
    GPIO_ResetBits(GPIO_GetPin(EPD_CS_PIN));
    spi_write_byte(cmd);

    if (n_data > 0)
    {
        GPIO_SetBits(GPIO_GetPin(EPD_DC_PIN));
        __builtin_va_list ap;
        __builtin_va_start(ap, n_data);
        for (int i = 0; i < n_data; i++)
            spi_write_byte((uint8_t)__builtin_va_arg(ap, int));
        __builtin_va_end(ap);
    }

    GPIO_SetBits(GPIO_GetPin(EPD_CS_PIN));
}

void epd_stream_data(const uint8_t *buf, uint32_t len)
{
    GPIO_SetBits(GPIO_GetPin(EPD_DC_PIN));
    GPIO_ResetBits(GPIO_GetPin(EPD_CS_PIN));
    for (uint32_t i = 0; i < len; i++)
        spi_write_byte(buf[i]);
    GPIO_SetBits(GPIO_GetPin(EPD_CS_PIN));
}

void epd_stream_const(uint8_t value, uint32_t n)
{
    GPIO_SetBits(GPIO_GetPin(EPD_DC_PIN));
    GPIO_ResetBits(GPIO_GetPin(EPD_CS_PIN));
    for (uint32_t i = 0; i < n; i++)
        spi_write_byte(value);
    GPIO_SetBits(GPIO_GetPin(EPD_CS_PIN));
}

/* Assumed active HIGH, as on EL097R2CRN. */
bool epd_wait_busy(void)
{
    uint32_t waited_ms = 0;
    while (GPIO_ReadInputDataBit(GPIO_GetPin(EPD_BUSY_PIN)) == Bit_SET)
    {
        platform_delay_ms(10);
        waited_ms += 10;
        if (waited_ms >= 30000u)
        {
            uart_printf("EPD BUSY timeout\n");
            return false;
        }
    }
    return true;
}

/* Exact reset shape reconstructed from the stock firmware:
 * RST LOW 2 ms -> RST HIGH 2 ms -> CS HIGH 2 ms -> SWRESET (0x12) -> 10 ms.
 */
static void epd_hw_reset_stock(void)
{
    GPIO_ResetBits(GPIO_GetPin(EPD_RST_PIN));
    platform_delay_ms(2);
    GPIO_SetBits(GPIO_GetPin(EPD_RST_PIN));
    platform_delay_ms(2);
    GPIO_SetBits(GPIO_GetPin(EPD_CS_PIN));
    platform_delay_ms(2);
    epd_cmd(0x12);
    platform_delay_ms(10);
}

/* Both banks retain v2's confirmed working data entry mode 0x02
 * (X decrement, Y increment) and identical normal address windows.
 * In v2, changing 0x91 to a different mode made the other half go red.
 * V3 does not change the hardware direction of either bank.
 */
static void epd_configure_bank(uint8_t bank)
{
    epd_write(epd_bank_opcode(bank, 0x11), 1, 0x02);
    epd_write(epd_bank_opcode(bank, 0x44), 4, (int)(EPD_X_LAST & 0xFFu),
              (int)(EPD_X_LAST >> 8), 0x00, 0x00);
    epd_write(epd_bank_opcode(bank, 0x45), 4, 0x00, 0x00,
              (int)(EPD_BANK_Y_LAST & 0xFFu), (int)(EPD_BANK_Y_LAST >> 8));
}

static void epd_select_at(uint8_t bank, bool red, uint16_t y)
{
    epd_write(epd_bank_opcode(bank, 0x4E), 2,
              (int)(EPD_X_LAST & 0xFFu), (int)(EPD_X_LAST >> 8));
    epd_write(epd_bank_opcode(bank, 0x4F), 2, (int)(y & 0xFFu), (int)(y >> 8));
    epd_cmd(epd_bank_opcode(bank, red ? 0x26 : 0x24));
}

static void epd_log_half(uint8_t half, bool red)
{
    uart_printf("EL122 v3: half=%u bank=%u plane=%s rows=%u sw_rotate=%u\n",
                (unsigned)half, (unsigned)epd_bank_for_half(half),
                red ? "RED" : "BW", (unsigned)EPD_BANK_HEIGHT,
                (unsigned)epd_half_rotated(half));
}

void epd_begin_plane(uint8_t half, bool red)
{
    epd_log_half(half, red);
    epd_select_at(epd_bank_for_half(half), red, 0);
}

/* For the rotated bank, explicitly select the row in reverse Y order
 * every time (without changing the common auto-step mode).
 * Keep the primary stream identical to working v2: one begin per plane.
 * No per-row UART output or large framebuffer required. */
bool epd_prepare_row(uint32_t row, bool red)
{
    const uint8_t half = (uint8_t)(row / EPD_BANK_HEIGHT);
    const bool rotated = epd_half_rotated(half);
    const uint16_t local = (uint16_t)(row % EPD_BANK_HEIGHT);

    if (rotated) {
        if (local == 0) epd_log_half(half, red);
        epd_select_at(epd_bank_for_half(half), red,
                      epd_ram_row_for_logical_row(row));
    } else if (local == 0) {
        epd_begin_plane(half, red);
    }
    return rotated;
}

void epd_fill_plane(bool red, uint8_t value)
{
    for (uint8_t half = 0; half < EPD_BANK_COUNT; half++) {
        epd_begin_plane(half, red);
        epd_stream_const(value, EPD_BANK_BYTES);
    }
}

/* Full refresh sequence reconstructed from stock firmware (~0x43B00). */
void epd_refresh(void)
{
    epd_write(0x22, 1, 0xF7);
    epd_cmd(0x20);
    platform_delay_ms(10);
}

/* -------------------------------------------------------------------------
 * Controller initialisation
 * -------------------------------------------------------------------------
 * This command stream is taken from the decrypted original EL097R2CRN
 * firmware, except for two 960x384 RAM windows:
 *   0x03BF = 959 source end; 0x017F = 383 gate end per bank.
 * No EL122-specific voltage, LUT, timing or GPIO changes.
 * Only use the known secondary addressing commands of EL058.
 * Do not assume that unrelated commands accept a 0x80 prefix.
 */
bool epd_init(void)
{
    GPIO_InitTypeDef g;
    GPIO_StructInit(&g);

    g.GPIO_Pin  = GPIO_GetPin(EPD_PWR_PIN)  | GPIO_GetPin(EPD_BS_PIN)  |
                  GPIO_GetPin(EPD_CS_PIN)   | GPIO_GetPin(EPD_RST_PIN) |
                  GPIO_GetPin(EPD_DC_PIN)   | GPIO_GetPin(EPD_CLK_PIN) |
                  GPIO_GetPin(EPD_MOSI_PIN);
    g.GPIO_Mode = GPIO_Mode_OUT;
    GPIO_Init(&g);

    g.GPIO_Pin  = GPIO_GetPin(EPD_BUSY_PIN);
    g.GPIO_Mode = GPIO_Mode_IN;
    GPIO_Init(&g);

    /* Stock-compatible idle states. */
    GPIO_ResetBits(GPIO_GetPin(EPD_PWR_PIN));
    GPIO_ResetBits(GPIO_GetPin(EPD_BS_PIN));
    GPIO_SetBits  (GPIO_GetPin(EPD_CS_PIN));
    GPIO_SetBits  (GPIO_GetPin(EPD_RST_PIN));
    GPIO_ResetBits(GPIO_GetPin(EPD_DC_PIN));
    GPIO_ResetBits(GPIO_GetPin(EPD_CLK_PIN));
    GPIO_ResetBits(GPIO_GetPin(EPD_MOSI_PIN));

    /* Stock board init enables P0_5 after a 10 ms settling interval. */
    platform_delay_ms(10);
    GPIO_SetBits(GPIO_GetPin(EPD_PWR_PIN));
    platform_delay_ms(2);

    epd_hw_reset_stock();

    epd_write(0x46, 1, 0xF7);
    if (!epd_wait_busy()) { epd_board_sleep(); return false; }
    platform_delay_ms(2);

    epd_write(0x47, 1, 0xF7);
    if (!epd_wait_busy()) { epd_board_sleep(); return false; }
    platform_delay_ms(2);

    epd_write(0x0C, 5, 0xAE, 0xC7, 0xC3, 0xC0, 0x80);

    /* Gate count = 384 per half.  No secondary voltage, reset or
     * gate-output commands are issued. */
    epd_write(0x01, 3, (int)(EPD_BANK_Y_LAST & 0xFFu), (int)(EPD_BANK_Y_LAST >> 8), 0x00);

    epd_configure_bank(0);
    epd_configure_bank(1);

    uart_printf("EL122 v3: 2x960x384; first_bank=%u slave_sw_rotate=%u\n",
                (unsigned)EL122_FIRST_BANK, (unsigned)EL122_SLAVE_SW_ROTATE);

    /* Stock firmware derives this byte from display configuration bits.
     * The normal/default path resolves to 0x01. */
    epd_write(0x3C, 1, 0x01);

    epd_write(0x18, 1, 0x80);
    epd_write(0x22, 1, 0xF7);
    return true;
}

void epd_display_white(void)
{
    epd_fill_plane(false, 0xFF);
    epd_fill_plane(true, 0x00);

    epd_refresh();
    epd_wait_busy();
}

void epd_sleep(void)
{
    /* The EL097R2CRN stock firmware does not issue a 0x10 deep-sleep
     * command on the normal refresh-complete path.  It waits about 200 ms
     * after BUSY clears and then shuts the board pins down, with EPD_PWR
     * handled last.  This path does the same. */
    platform_delay_ms(200);
}

/* -------------------------------------------------------------------------
 * Board pad/pinmux setup
 * ------------------------------------------------------------------------- */
void epd_board_init(void)
{
    RCC_PeriphClockCmd(APBPeriph_GPIO, APBPeriph_GPIO_CLOCK, ENABLE);

    Pad_Config(EPD_PWR_PIN,  PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE, PAD_OUT_ENABLE,  PAD_OUT_LOW);
    Pad_Config(EPD_BS_PIN,   PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE, PAD_OUT_ENABLE,  PAD_OUT_LOW);
    Pad_Config(EPD_CS_PIN,   PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE, PAD_OUT_ENABLE,  PAD_OUT_HIGH);
    Pad_Config(EPD_RST_PIN,  PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE, PAD_OUT_ENABLE,  PAD_OUT_HIGH);
    Pad_Config(EPD_DC_PIN,   PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE, PAD_OUT_ENABLE,  PAD_OUT_LOW);
    Pad_Config(EPD_CLK_PIN,  PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE, PAD_OUT_ENABLE,  PAD_OUT_LOW);
    Pad_Config(EPD_MOSI_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE, PAD_OUT_ENABLE,  PAD_OUT_LOW);
    Pad_Config(EPD_BUSY_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE, PAD_OUT_DISABLE, PAD_OUT_LOW);

    Pinmux_Config(EPD_PWR_PIN,  DWGPIO);
    Pinmux_Config(EPD_BS_PIN,   DWGPIO);
    Pinmux_Config(EPD_CS_PIN,   DWGPIO);
    Pinmux_Config(EPD_RST_PIN,  DWGPIO);
    Pinmux_Config(EPD_DC_PIN,   DWGPIO);
    Pinmux_Config(EPD_CLK_PIN,  DWGPIO);
    Pinmux_Config(EPD_MOSI_PIN, DWGPIO);
    Pinmux_Config(EPD_BUSY_PIN, DWGPIO);
}

void epd_board_sleep(void)
{
    /* Stock shutdown releases all interface pins first and P0_5/PWR last. */
    Pinmux_Config(EPD_BS_PIN,   IDLE_MODE);
    Pinmux_Config(EPD_BUSY_PIN, IDLE_MODE);
    Pinmux_Config(EPD_RST_PIN,  IDLE_MODE);
    Pinmux_Config(EPD_DC_PIN,   IDLE_MODE);
    Pinmux_Config(EPD_CS_PIN,   IDLE_MODE);
    Pinmux_Config(EPD_CLK_PIN,  IDLE_MODE);
    Pinmux_Config(EPD_MOSI_PIN, IDLE_MODE);

    Pinmux_Deinit(EPD_BS_PIN);
    Pinmux_Deinit(EPD_BUSY_PIN);
    Pinmux_Deinit(EPD_RST_PIN);
    Pinmux_Deinit(EPD_DC_PIN);
    Pinmux_Deinit(EPD_CS_PIN);
    Pinmux_Deinit(EPD_CLK_PIN);
    Pinmux_Deinit(EPD_MOSI_PIN);

    platform_delay_ms(20);
    GPIO_ResetBits(GPIO_GetPin(EPD_PWR_PIN));
    Pinmux_Config(EPD_PWR_PIN, IDLE_MODE);
    Pinmux_Deinit(EPD_PWR_PIN);
}

void epd_draw_full(void)
{
    epd_board_init();
    if (!epd_init()) return;
    epd_display_white();
    epd_sleep();
    epd_board_sleep();
}

/* Compatibility API: buffer just one row for the software reversal.
 * Caller supplies controller-order bytes, as in v2. */
static bool compat_ready = false;
static bool compat_red = false;
static uint32_t compat_bytes = 0;
static uint8_t compat_row[EPD_ROW_BYTES];

void EPD_Display_start(uint8_t color)
{
    epd_board_init();
    compat_ready = epd_init();
    if (!compat_ready) return;
    compat_red = color != 0;
    compat_bytes = 0;
}

void EPD_Display_byte(uint8_t data)
{
    if (!compat_ready || compat_bytes >= EPD_BUF_SIZE) return;
    compat_row[compat_bytes % EPD_ROW_BYTES] = data;
    compat_bytes++;
    if (compat_bytes % EPD_ROW_BYTES == 0) {
        const uint32_t row = compat_bytes / EPD_ROW_BYTES - 1u;
        if (epd_prepare_row(row, compat_red)) epd_reverse_row(compat_row);
        epd_stream_data(compat_row, EPD_ROW_BYTES);
    }
}

void EPD_Display_color_change(uint8_t color)
{
    if (!compat_ready) return;
    compat_red = color != 0;
    compat_bytes = 0;
}

void EPD_Display_end(void)
{
    if (!compat_ready) return;
    compat_ready = false;
    epd_refresh();
    epd_wait_busy();
    epd_sleep();
    epd_board_sleep();
}
