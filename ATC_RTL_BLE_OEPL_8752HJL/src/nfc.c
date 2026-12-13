/*
 * NFC field-detect wake for the RTL8752HJL.
 *
 * The NFC chip is powered by the phone's RF field and raises one pad
 * (field detect). This file does not talk I2C. It leaves NFC_PWR,
 * NFC_SDA and NFC_SCL as inputs without pull, so the chip is never
 * powered by the tag.
 *
 * The wake pin is EPD_NFC_FD_PIN from panel_config.h (P2_2).
 *
 * System_Handler is required once a pad wake is enabled: the startup
 * file points that vector at an infinite loop unless this file defines it.
 * The handler only clears the wake flag and posts a message. Printing,
 * BLE and the LED run later in nfc_handle_wake(), on the app task.
 */

#include "nfc.h"

#include <stdio.h>
#include <app_msg.h>
#include <app_task.h>
#include "board.h"
#include "panel_config.h"
#include "peripheral_app.h"
#include "led.h"
#include "app_flags.h"
#if F_BT_DLPS_EN
#include <dlps.h>
#endif
#include <rtl876x_rcc.h>
#include <rtl876x_pinmux.h>
#include <rtl876x_gpio.h>
#include <os_timer.h>
#include <os_sched.h>
#include <rtl876x_aon_wdg.h>

#if EPD_HAS_NFC

#define NFC_DEBOUNCE_MS 2000u

/* mode 1, on-time 8 ms (one 10 ms tick), green (RGB332 G=4), 2 flashes
 * 100 ms apart, one pass. Same byte order as led.c. */
static const uint8_t nfc_led_confirm[12] = {
    0x81, 0x10, 0x12, 0x00,
    0x00, 0x00, 0x00,
    0x00, 0x00, 0x00,
    0x00, 0x00
};

static uint8_t wake_seen;
static uint64_t last_nfc_wake_ms;

static uint8_t fd_is_active(void)
{
    uint8_t level = GPIO_ReadInputDataBit(GPIO_GetPin(EPD_NFC_FD_PIN));
    if (EPD_NFC_FD_POL == PAD_WAKEUP_POL_HIGH)
        return level != 0;
    return level == 0;
}

static void fd_as_input(uint8_t pin, uint8_t pull)
{
    GPIO_InitTypeDef g;
    uint32_t gpio_pin = GPIO_GetPin(pin);

    Pad_Config(pin, PAD_PINMUX_MODE, PAD_IS_PWRON, pull, PAD_OUT_DISABLE, PAD_OUT_LOW);
    Pinmux_Config(pin, DWGPIO);
    if (gpio_pin == 0xFFu)
    {
        printf("NFC: pad %u has no GPIO map\n", pin);
        return;
    }
    GPIO_StructInit(&g);
    g.GPIO_Pin = gpio_pin;
    g.GPIO_Mode = GPIO_Mode_IN;
    GPIO_Init(&g);
}


void nfc_init(void)
{
    RCC_PeriphClockCmd(APBPeriph_GPIO, APBPeriph_GPIO_CLOCK, ENABLE);

    settings.dynamic_nfc_pinout.SDA = NFC_SDA_PIN;
    settings.dynamic_nfc_pinout.SCL = NFC_SCL_PIN;
    settings.dynamic_nfc_pinout.CS = NFC_PWR_PIN;
    settings.dynamic_nfc_pinout.IRQ = EPD_NFC_FD_PIN;
    settings.nfc_pinout = &settings.dynamic_nfc_pinout;
    settings.nfc_available = 1;

    fd_as_input(EPD_NFC_FD_PIN, EPD_NFC_FD_PULL);

    /* NFC_PWR floating, SDA/SCL without pull: the chip runs from the
     * phone's field and drives P2_2 by itself. Measured on a Solum 2.8:
     * P2_2 moves with NFC_PWR high or floating, never with
     * NFC_PWR driven low (that grounds the chip supply). Powered, an NTAG
     * I2C draws ~150-240 uA. A pull on SDA/SCL would feed the unpowered
     * chip through its clamps. PAD_SW_MODE holds this through deep sleep. */
    Pad_Config(NFC_PWR_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_NONE,
               PAD_OUT_DISABLE, PAD_OUT_LOW);
    Pad_Config(NFC_SDA_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_NONE,
               PAD_OUT_DISABLE, PAD_OUT_LOW);
    Pad_Config(NFC_SCL_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_NONE,
               PAD_OUT_DISABLE, PAD_OUT_LOW);
    printf("NFC: field detect pad %u\n", (unsigned)EPD_NFC_FD_PIN);
}

void nfc_dlps_enter(void)
{
    uint8_t active = fd_is_active();

    /* Latch the pad before sleep. Read the level first, while GPIO still
     * drives the input. */
    Pad_ControlSelectValue(EPD_NFC_FD_PIN, PAD_SW_MODE);
    Pad_ClearWakeupINTPendingBit(EPD_NFC_FD_PIN);
    if (active)
    {
        System_WakeUpPinDisable(EPD_NFC_FD_PIN);
        return;
    }
    /* No hardware debounce: the phone's field comes in short bursts, and a
     * debounced wake is reported by System_DebounceWakeupStatus(), not by
     * the per-pin flag System_Handler checks. nfc_handle_wake() debounces. */
    System_WakeUpPinEnable(EPD_NFC_FD_PIN, EPD_NFC_FD_POL, PAD_WK_DEBOUNCE_DISABLE, 0);
}

void nfc_dlps_exit(void)
{
    Pad_ControlSelectValue(EPD_NFC_FD_PIN, PAD_PINMUX_MODE);
}

void System_Handler(void)
{
    if (System_WakeUpInterruptValue(EPD_NFC_FD_PIN) == SET)
    {
        T_IO_MSG msg;
        Pad_ClearWakeupINTPendingBit(EPD_NFC_FD_PIN);
        /* Phone still on the tag would otherwise re-enter this handler
         * on every wake. nfc_dlps_enter() arms the pin again once the
         * level is idle. */
        System_WakeUpPinDisable(EPD_NFC_FD_PIN);
        msg.type = IO_MSG_TYPE_NFC_WAKE;
        msg.subtype = 0;
        msg.u.param = 0;
        app_send_msg_to_apptask(&msg);
    }
}

void nfc_handle_wake(void)
{
    uint64_t now = os_sys_time_get();
    if (wake_seen && (now - last_nfc_wake_ms) < NFC_DEBOUNCE_MS)
        return;
    wake_seen = 1;
    last_nfc_wake_ms = now;

    if (deepsleep_nfc_tap())
        return;

    printf("NFC: wake detected\n");
    wake_reason_set(WAKE_ADV_NFC);
    adv_burst_start();
#if EPD_HAS_LED
    led_set_pattern(nfc_led_confirm);
#endif
}

#else /* !EPD_HAS_NFC */

void nfc_init(void)
{
}

void nfc_dlps_enter(void)
{
}

void nfc_dlps_exit(void)
{
}

void nfc_handle_wake(void)
{
}

#endif /* EPD_HAS_NFC */
