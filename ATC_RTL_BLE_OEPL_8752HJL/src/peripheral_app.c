/*============================================================================*
 *                              Header Files
 *============================================================================*/
#include <trace.h>
#include "log_uart.h"
#include <string.h>
#include <gap.h>
#include <gap_adv.h>
#include <gap_le.h>
#include <gap_bond_le.h>
#include <profile_server.h>
#include <gap_msg.h>
#include <simple_ble_service.h>
#include <bas.h>
#include <app_msg.h>
#include <peripheral_app.h>
#include <gap_conn_le.h>
#include <app_section.h>
#include <stdio.h>
#include <ftl.h>
#include <os_timer.h>
#include <app_task.h>
#include "battery.h"
#include "drawing.h"
#include "boot_screen.h"
#include "rtl876x_wdg.h"
#include "custom_service.h"
#include "ble_cmd_handler.h"
#include "ota.h"
#include "mac_edit.h"
#include "panel_config.h"
#include "platform_utils.h"
#include "nfc.h"
#include "led.h"
#include "app_flags.h"
#include <dlps.h>
#include <rtl876x_aon_wdg.h>


/* ---- Async EPD refresh --------------------------------------------------- */
/* 200 ms timer that polls BUSY pin after drawImageAtAddress() triggers refresh. */
static void *epd_poll_timer = NULL;

static void epd_poll_timer_cb(void *arg)
{
    T_IO_MSG msg;
    msg.type = IO_MSG_TYPE_EPD_POLL;
    msg.subtype = 0;
    msg.u.param = 0;
    app_send_msg_to_apptask(&msg);
}
/* -------------------------------------------------------------------------- */

/* The 6-byte Static Random Address we actually advertise with.*/
static uint8_t g_ble_rand_addr[6];

void ble_addr_early_init(void)
{
    gap_get_param(GAP_PARAM_BD_ADDR, &g_ble_rand_addr);
    printf("Our MAC: %02X:%02X:%02X:%02X:%02X:%02X\n",
           g_ble_rand_addr[5], g_ble_rand_addr[4], g_ble_rand_addr[3],
           g_ble_rand_addr[2], g_ble_rand_addr[1], g_ble_rand_addr[0]);

    // Check if MAC is the stock default: 25:63:87:4C:E0:00
    // In g_ble_rand_addr: [0]=0x00, [1]=0xE0, [2]=0x4C, [3]=0x87, [4]=0x63, [5]=0x25
    if (g_ble_rand_addr[0] == 0x00 && g_ble_rand_addr[1] == 0xE0 &&
        g_ble_rand_addr[2] == 0x4C && g_ble_rand_addr[3] == 0x87 &&
        g_ble_rand_addr[4] == 0x63 && g_ble_rand_addr[5] == 0x25) {

        printf("MAC EDIT: Default stock MAC detected. Generating random MAC...\n");

        uint8_t new_mac[6];
        uint32_t r1 = platform_random(0xFFFFFF);
        uint32_t r2 = platform_random(0xFFFFFF);

        new_mac[0] = (uint8_t)(r1 & 0xFF);
        new_mac[1] = (uint8_t)((r1 >> 8) & 0xFF);
        new_mac[2] = (uint8_t)((r1 >> 16) & 0xFF);
        new_mac[3] = (uint8_t)(r2 & 0xFF);
        new_mac[4] = (uint8_t)((r2 >> 8) & 0xFF);
        new_mac[5] = (uint8_t)((r2 >> 16) & 0xFF);

        // Let's ensure it's not the same default again by some miracle
        if (new_mac[0] == 0x00 && new_mac[1] == 0xE0) new_mac[0] = 0x01;

        mac_edit_update(new_mac);
        // mac_edit_update reboots, so we never get here
    }
}

T_SERVER_ID custom_srv_id;

T_GAP_DEV_STATE gap_dev_state = {0, 0, 0, 0};                  /**< GAP device state */
T_GAP_CONN_STATE gap_conn_state = GAP_CONN_STATE_DISCONNECTED; /**< GAP connection state */

/* ---- log stream -----------------------------------------------------------
 * What the tag prints, pushed to the client as it is printed. The ring in
 * retarget.c collects it; this empties the ring over the connection.
 *
 * Pushed from the app task rather than from the timer: a notification in the
 * same place as every other one. The timer only posts a message.
 *
 * LOG_CHUNK is what fits comfortably in one notification. Nothing is dropped
 * from the ring until the stack has taken it, so a push that finds no credits
 * costs nothing but a retry on the next tick. */
#define LOG_PUSH_TICK_MS 250
#define LOG_CHUNK 176

static void *log_timer = NULL;
static uint8_t log_stream_on = 0;
static volatile uint8_t log_push_pending = 0;

static void log_timer_cb(void *arg)
{
    T_IO_MSG msg;
    (void)arg;
    /* Nothing printed since the last tick: do not wake the app task for it.
     * A tag that is quiet costs no more than the timer itself. */
    if (log_ring_pending() == 0)
        return;
    /* One push on its way at a time. The app task is busy for tens of
     * seconds while a panel refreshes, and a tick every 250 ms would put a
     * hundred messages into an IO queue that holds 32 - a queue the draw and
     * the EPD poll share. The overflow would be printed, every printed line
     * is more log to push, and the next tick would try again. The text waits
     * in the ring instead, which is what the ring is for. */
    if (log_push_pending)
        return;
    msg.type = IO_MSG_TYPE_LOG_PUSH;
    msg.subtype = 0;
    msg.u.param = 0;
    log_push_pending = 1;
    if (!app_send_msg_to_apptask(&msg))
        log_push_pending = 0;
}

uint8_t log_stream_enable(uint8_t on)
{
    if (!on)
    {
        log_stream_on = 0;
        log_push_pending = 0;
        log_ring_enable(0);
        if (log_timer != NULL)
            os_timer_stop(&log_timer);
        return 1;
    }
    if (!log_ring_enable(1))
    {
        printf("LOG: no memory for the ring\n");
        return 0;
    }
    log_stream_on = 1;
    if (log_timer == NULL)
        os_timer_create(&log_timer, "log_push", 0, LOG_PUSH_TICK_MS, true,
                        log_timer_cb);
    os_timer_start(&log_timer);
    return 1;
}

static void log_stream_push(void)
{
    uint8_t buf[2 + LOG_CHUNK];
    uint16_t n;

    log_push_pending = 0;
    if (!log_stream_on || gap_conn_state != GAP_CONN_STATE_CONNECTED)
        return;
    /* Everything printed from here until the stack reports the notification
     * as sent stays out of the ring - see log_ring_hold() and the send
     * complete event in app_profile_callback(). Without it, the line the
     * stack prints about sending the log would itself become log to send. */
    log_ring_hold(1);
    n = log_ring_peek((char *)&buf[2], LOG_CHUNK);
    if (n == 0)
    {
        log_ring_hold(0);
        return;
    }
    buf[0] = (uint8_t)(BLE_CMD_ACK_LOG_DATA >> 8);
    buf[1] = (uint8_t)(BLE_CMD_ACK_LOG_DATA & 0xFFu);
    if (app_send_custom_notification(0, buf, (uint16_t)(n + 2)))
        log_ring_drop(n);
    else
        log_ring_hold(0);       /* nothing on its way, nothing to wait for */
}

/* ---- idle connection ------------------------------------------------------
 * A link nobody is using is not free. The tag has to be awake for every
 * connection event for as long as the connection is up, many times a second,
 * whether anything is being asked of it or not - and that is the difference
 * between a tag that lasts years on its battery and one that does not.
 *
 * Until now the only way out was the central hanging up or its supervision
 * timeout expiring after it was gone for good, and a browser tab left open or
 * a phone whose screen went off does neither: it holds the link indefinitely.
 * The tag cannot tell "still needed" from "forgotten", so after five minutes
 * in which nothing arrived it hangs up itself. Nothing is lost - it goes on
 * advertising, so the next client simply connects again.
 *
 * Measured on what arrives, not on what the tag sends. The other direction
 * would defeat the timeout: the tag's own notifications would keep its link
 * alive with nobody at the other end.
 *
 * Counted in ticks rather than against a clock, because a count cannot wrap
 * and needs no time source: ble_conn_touch() puts it back to zero on every
 * incoming command, including every block of an image transfer. Five minutes
 * is deliberately longer than the three the upload page uses, so in normal
 * use the client is the one that says goodbye and this is only the backstop
 * for one that never does. */
#define BLE_IDLE_TICK_MS 10000
#define BLE_IDLE_TICKS   30     /* 30 x 10 s = 5 minutes */

static void *idle_timer = NULL;
static uint8_t idle_ticks = 0;

/* Called for everything that arrives from the central - and only from
 * there. The log stream deliberately does not come through here: text the tag
 * sends out is not a sign that anyone is still listening, and counting it
 * would mean a client that asked for the log once keeps the tag awake for
 * ever. The client's own re-arm of the stream does count, because that is the
 * client talking. */
void ble_conn_touch(void)
{
    idle_ticks = 0;
}

static void idle_timer_cb(void *arg)
{
    (void)arg;
    if (gap_conn_state != GAP_CONN_STATE_CONNECTED)
        return;
    if (++idle_ticks < BLE_IDLE_TICKS)
        return;
    idle_ticks = 0;
    printf("BLE: nothing received for %u s, hanging up\n",
           (unsigned)(BLE_IDLE_TICK_MS / 1000u * BLE_IDLE_TICKS));
    le_disconnect(0);
}

static void idle_watch_start(void)
{
    idle_ticks = 0;
    if (idle_timer == NULL)
        os_timer_create(&idle_timer, "ble_idle", 0, BLE_IDLE_TICK_MS, true,
                        idle_timer_cb);
    os_timer_start(&idle_timer);
}

static void idle_watch_stop(void)
{
    if (idle_timer != NULL)
        os_timer_stop(&idle_timer);
}

/* ---- reboot ---------------------------------------------------------------
 * A reboot over BLE has to leave the client with a complete answer, and the
 * order of that matters more than the speed:
 *
 *   1. the command handler queues the ACK and asks for a reboot,
 *   2. the stack reports the ACK as sent,
 *   3. the tag waits for the client to hang up,
 *   4. the link is down - only now does the chip reset.
 *
 * Step 3 is the one that is easy to get wrong, and hanging up here instead of
 * waiting is what made a reboot repeat for ever. A client reads its
 * notifications in a loop of its own, and a disconnect that arrives first
 * ends the session with the answer still unread: its reboot command never
 * completed, so it sent it again on the next connection, and again. Waiting
 * for the client to close the session is also the only acknowledgement it
 * gets that the command was carried out.
 *
 * Resetting with the link still up looks the same from the other side: the
 * client keeps the connection open until its supervision timeout runs out
 * and then reports a link loss, which is not what happened.
 *
 * Every step waits for an event and has a timeout beside it, because none of
 * the events is guaranteed: an ACK can fail to go out, a client can stop
 * reading, a central can vanish mid-connection. A tag that has been told to
 * restart has to come back up either way. */
#define REBOOT_ACK_TIMEOUT_MS  3000  /* for the ACK to leave the tag */
#define REBOOT_PEER_TIMEOUT_MS 2000  /* for the client to hang up */
#define REBOOT_LINK_TIMEOUT_MS 2000  /* for the link to be down */

#define REBOOT_IDLE      0
#define REBOOT_WAIT_ACK  1  /* ACK queued, waiting for it to go out */
#define REBOOT_WAIT_PEER 2  /* ACK is out, waiting for the client to hang up */
#define REBOOT_WAIT_LINK 3  /* hung up here, waiting for the link to be down */

static uint8_t reboot_state = REBOOT_IDLE;
static void *reboot_timer = NULL;

/* The same hang-up sequence ends a deep sleep request: 1 when the last step
 * is deepsleep_start() instead of a reset. See deepsleep_request(). */
static uint8_t sleep_after_hangup = 0;
static void deepsleep_start(void);

static void reboot_now(void)
{
    printf("REBOOT: resetting\n");
    /* Clean and immediate restart, the same call the MAC change and the
     * firmware update use. Does not return. */
    WDG_SystemReset(RESET_ALL, UPPER_CMD_RESET);
}

/* Last step of the hang-up sequence: reset, or go to deep sleep. */
static void hangup_finish(void)
{
    if (sleep_after_hangup)
        deepsleep_start();
    else
        reboot_now();
}

/* Last resort: the client is not letting go, so end the link from here. The
 * reset follows from app_handle_conn_state_evt(). */
static void reboot_hang_up(void)
{
    reboot_state = REBOOT_WAIT_LINK;
    os_timer_restart(&reboot_timer, REBOOT_LINK_TIMEOUT_MS);
    if (le_disconnect(0) != GAP_CAUSE_SUCCESS)
    {
        printf("REBOOT: no disconnect possible, going on anyway\n");
        hangup_finish();
    }
    else
    {
        printf("REBOOT: hanging up\n");
    }
}

static void reboot_timer_cb(void *arg)
{
    (void)arg;
    switch (reboot_state)
    {
    case REBOOT_WAIT_ACK:
        /* The ACK did not make it out, so there is nothing for the client to
         * read and no point waiting for it to hang up. */
        printf("REBOOT: ACK not sent in time\n");
        reboot_hang_up();
        break;

    case REBOOT_WAIT_PEER:
        /* The client has its ACK but is keeping the connection. */
        printf("REBOOT: client did not hang up\n");
        reboot_hang_up();
        break;

    default:
        printf("REBOOT: link did not go down, going on anyway\n");
        hangup_finish();
        break;
    }
}

/* Called for every notification the stack has finished sending. */
static void reboot_notify_sent(void)
{
    if (reboot_state != REBOOT_WAIT_ACK)
        return;
    printf("REBOOT: ACK is out, waiting for the client to hang up\n");
    reboot_state = REBOOT_WAIT_PEER;
    os_timer_restart(&reboot_timer, REBOOT_PEER_TIMEOUT_MS);
}

/* Starts the hang-up sequence on an open connection. */
static void hangup_request(void)
{
    if (reboot_timer == NULL)
        os_timer_create(&reboot_timer, "reboot", 0, REBOOT_ACK_TIMEOUT_MS, false,
                        reboot_timer_cb);
    reboot_state = REBOOT_WAIT_ACK;
    os_timer_restart(&reboot_timer, REBOOT_ACK_TIMEOUT_MS);
    printf("REBOOT: waiting for the ACK to go out\n");
}

void reboot_request(void)
{
    sleep_after_hangup = 0;     /* a reset overrides a pending deep sleep */
    if (gap_conn_state != GAP_CONN_STATE_CONNECTED)
    {
        reboot_now();           /* nothing to say goodbye to */
        return;
    }
    hangup_request();
}
/* -------------------------------------------------------------------------- */

struct BleAdvDataStruct ble_adv_data;
settings_struct settings = {
    .oepl_hw_type = EPD_OEPL_HW,
    .screen_available = 1,
    .screen_type = 1,
    .screen_functions = 0,
    .screen_w_h_inversed_ble = 1,
    .screen_w_h_inversed = 0,
    .screen_h = EPD_SCREEN_H,
    .screen_w = EPD_SCREEN_W,
    .screen_h_offset = 0,
    .screen_w_offset = 0,
    .screen_colors = 3,
    .screen_color_black_invert = 1,
    .screen_color_second_invert = 0,

};
uint8_t device_name[OEPL_DEVICE_NAME_LEN] = "RTL_000000";

/*============================================================================*
 *                              Functions
 *============================================================================*/

#define CAPABILITY_HAS_LED 0x01
#define CAPABILITY_SUPPORTS_COMPRESSION 0x02
#define CAPABILITY_SUPPORTS_CUSTOM_LUTS 0x04
#define CAPABILITY_ALT_LUT_SIZE 0x08
#define CAPABILITY_HAS_EXT_POWER 0x10
#define CAPABILITY_HAS_WAKE_BUTTON 0x20
#define CAPABILITY_HAS_NFC 0x40
#define CAPABILITY_NFC_WAKE 0x80
#define CAPABILITY_IS_BLE 0x0100
/* This tag appends the shown image's CRC16 and a wake-up reason byte to its
 * advertisement, and answers BLE_CMD_GET_IMG_VER over a connection.
 *
 * Above the byte the OEPL protocol itself uses, on purpose: a receiver keeps
 * the advertisement's capabilities as "capabilities & 0xff", so everything
 * from bit 8 up is dropped by every receiver in the field and nothing that
 * reads the low byte changes behaviour. A receiver that looks at all 16 bits
 * can test this one and know the extra fields are there. */
#define CAPABILITY_ADV_EXTENDED 0x0200

uint16_t get_capabilities(void)
{
    uint16_t temp_capa = CAPABILITY_IS_BLE | CAPABILITY_SUPPORTS_COMPRESSION
                         | CAPABILITY_ADV_EXTENDED;
    if (settings.led_pinout != NULL)
        temp_capa |= CAPABILITY_HAS_LED;
    /* Wake only: the firmware cannot write the NFC chip (no I2C, no
     * pull-ups on the board), so it does not claim CAPABILITY_HAS_NFC,
     * which tells the AP it may send NFC content (DATATYPE_NFC_*). */
    if (settings.nfc_pinout != NULL)
        temp_capa |= CAPABILITY_NFC_WAKE;
    return temp_capa;
}

bool app_send_custom_notification(uint8_t conn_id, uint8_t *p_data, uint16_t len)
{
    return custom_service_send_notification(conn_id, custom_srv_id, p_data, len);
}

/* ---- advertised wake-up reason ------------------------------------------- */
/* See the description of the byte in peripheral_app.h. */

/* 0.625 ms units. 3200 = 2 s, the interval set in app_le_gap_init().
 * 160 = 100 ms, long enough for a gateway to notice a tag that just woke. */
#define ADV_INTERVAL_NORMAL 3200
#define ADV_INTERVAL_FAST   160
#define ADV_BURST_MS        10000

static uint16_t desired_adv_interval = ADV_INTERVAL_NORMAL;
static uint8_t adv_reconfig_pending = 0;
static void *adv_burst_timer = NULL;
static uint16_t last_battery_mv = 0;

static void adv_apply_interval(void)
{
    le_adv_set_param(GAP_PARAM_ADV_INTERVAL_MIN, sizeof(desired_adv_interval),
                     &desired_adv_interval);
    le_adv_set_param(GAP_PARAM_ADV_INTERVAL_MAX, sizeof(desired_adv_interval),
                     &desired_adv_interval);
}

/* Stop advertising if it is running. The idle event applies the new interval
 * and starts it again. A connected tag is not advertising; the disconnect
 * path applies the interval before it starts advertising. */
static void adv_reconfig_now_or_on_idle(void)
{
    if (deepsleep_active())
        return;                 /* advertising stays off until the reset */
    adv_reconfig_pending = 1;
    if (gap_conn_state == GAP_CONN_STATE_CONNECTED)
        return;
    if (gap_dev_state.gap_adv_state == GAP_ADV_STATE_ADVERTISING)
    {
        le_adv_stop();
        return;
    }
    adv_apply_interval();
    set_adv_data(last_battery_mv);
    adv_reconfig_pending = 0;
    if (gap_dev_state.gap_adv_state == GAP_ADV_STATE_IDLE)
        le_adv_start();
}

static void adv_burst_timer_cb(void *arg)
{
    T_IO_MSG msg;
    (void)arg;
    msg.type = IO_MSG_TYPE_ADV_BURST_END;
    msg.subtype = 0;
    msg.u.param = 0;
    app_send_msg_to_apptask(&msg);
}

void adv_burst_start(void)
{
    desired_adv_interval = ADV_INTERVAL_FAST;
    if (adv_burst_timer == NULL)
        os_timer_create(&adv_burst_timer, "adv_burst", 0, ADV_BURST_MS, false,
                        adv_burst_timer_cb);
    if (adv_burst_timer != NULL)
        os_timer_restart(&adv_burst_timer, ADV_BURST_MS);
    printf("NFC: adv interval %u for %u ms\n", ADV_INTERVAL_FAST, ADV_BURST_MS);
    adv_reconfig_now_or_on_idle();
}

static void adv_burst_end(void)
{
    desired_adv_interval = ADV_INTERVAL_NORMAL;
    printf("NFC: adv interval back to %u\n", ADV_INTERVAL_NORMAL);
    adv_reconfig_now_or_on_idle();
}

/* ---- Deep sleep (BLE_CMD_DEEPSLEEP) ---------------------------------------
 * What the OEPL tag firmware does with CMD_DO_DEEPSLEEP, on this chip: draw
 * a screen that says so, then stop until woken. Here the screen is the boot
 * screen information marked DEEP SLEEP, and the stop is the RTL8752 power-down
 * mode: BLE off, RAM lost, only a pad can wake it, and waking from it is a
 * restart. The NFC field detect pad is armed by io_dlps_enter_cb() as for
 * DLPS, so a phone tap brings the tag back up with its boot screen, exactly
 * like a power cycle.
 *
 *   request -> [hang-up, as for a reboot] -> stop advertising
 *           -> wait for a refresh in progress (DS_WAIT_EPD)
 *           -> draw the sleep screen (DS_DRAWING) -> power down (DS_DOWN)
 *
 * Each wait has a timeout so a panel that never releases BUSY cannot keep
 * the tag awake with BLE off. */
#define DS_IDLE     0
#define DS_WAIT_EPD 1
#define DS_DRAWING  2
#define DS_DOWN     3
#define DS_EPD_TIMEOUT_TICKS 300    /* epd_poll_timer ticks of 200 ms: 60 s */

static uint8_t ds_state = DS_IDLE;

uint8_t deepsleep_active(void)
{
    return ds_state != DS_IDLE;
}

#if EPD_HAS_DEEPSLEEP
static uint16_t ds_ticks = 0;

static void deepsleep_draw(void)
{
    ds_state = DS_DRAWING;
    ds_ticks = 0;
    printf("SLEEP: drawing the sleep screen\n");
    boot_screen_draw_sleep(g_ble_rand_addr, battery_measure_mv());
    os_timer_start(&epd_poll_timer);
}

static void deepsleep_power_down(void)
{
    ds_state = DS_DOWN;
    os_timer_stop(&epd_poll_timer);
    /* An LED pattern holds the chip active; stopping it hands the power
     * mode back before it is set below. */
    led_stop();
    /* The AON watchdog would otherwise restart the tag 30 s from now. */
    aon_wdg_disable();
#if F_BT_DLPS_EN
    printf("SLEEP: powering down\n");
    lps_mode_set(PLATFORM_POWERDOWN);
#else
    printf("SLEEP: no low power in this build, staying up with BLE off\n");
#endif
}

/* Called on every epd_poll_timer tick while a deep sleep is in progress.
 * done: no refresh is running any more. */
static void deepsleep_epd_poll(bool done)
{
    bool timeout = (++ds_ticks >= DS_EPD_TIMEOUT_TICKS);

    if (!done && !timeout)
        return;
    if (timeout)
        printf("SLEEP: panel still busy, going on anyway\n");
    if (ds_state == DS_WAIT_EPD)
        deepsleep_draw();
    else if (ds_state == DS_DRAWING)
        deepsleep_power_down();
}
#endif

static void deepsleep_start(void)
{
#if EPD_HAS_DEEPSLEEP
    reboot_state = REBOOT_IDLE;
    sleep_after_hangup = 0;
    if (reboot_timer != NULL)
        os_timer_stop(&reboot_timer);
    if (adv_burst_timer != NULL)
        os_timer_stop(&adv_burst_timer);
    adv_reconfig_pending = 0;
    ds_ticks = 0;
    ds_state = DS_WAIT_EPD;     /* before le_adv_stop: nothing restarts it */
    if (gap_dev_state.gap_adv_state != GAP_ADV_STATE_IDLE)
        le_adv_stop();
    led_stop();
    printf("SLEEP: BLE off\n");

    if (g_epd_refreshing)
    {
        /* An image is still being drawn; the sleep screen follows it. */
        os_timer_start(&epd_poll_timer);
        return;
    }
    deepsleep_draw();
#endif
}

void deepsleep_request(void)
{
#if EPD_HAS_DEEPSLEEP
    if (ds_state != DS_IDLE)
        return;
    sleep_after_hangup = 1;
    if (gap_conn_state != GAP_CONN_STATE_CONNECTED)
    {
        deepsleep_start();
        return;
    }
    /* Same goodbye as a reboot: the ACK goes out, the client hangs up, and
     * only then does the tag stop answering. */
    hangup_request();
#else
    printf("SLEEP: not on this panel, command only acknowledged\n");
#endif
}

uint8_t deepsleep_nfc_tap(void)
{
    switch (ds_state)
    {
    case DS_IDLE:
        return 0;
    case DS_DOWN:
        /* Tapped between the request to power down and the chip actually
         * doing it: what the screen promises is a wake-up, so restart. */
        printf("SLEEP: NFC tap, waking up\n");
        reboot_now();
        return 1;
    default:
        /* Still drawing the sleep screen: let it finish. */
        return 1;
    }
}
/* -------------------------------------------------------------------------- */

/* A fresh start is an event in itself, so this is the state after every
 * reset: the C startup puts these back here, which is exactly right - the
 * boot screen below has just replaced whatever was on the panel. Deep sleep
 * (DLPS) is not a reset and keeps them, so waking up to advertise does not
 * look like a restart. */
static uint8_t wake_adv_code = WAKE_ADV_REBOOT;
static uint8_t wake_adv_counter = 0;

uint8_t wake_reason_adv_byte(void)
{
    return (uint8_t)((wake_adv_counter << 4) | wake_adv_code);
}

void wake_reason_set(uint8_t code)
{
    wake_adv_counter = (uint8_t)((wake_adv_counter + 1u) & 0x0Fu);
    if (wake_adv_counter == 0)
        wake_adv_counter = 1;
    wake_adv_code = (uint8_t)(code & 0x0Fu);
    adv_refresh();
}

void wake_reason_served(void)
{
    if (wake_adv_code == WAKE_ADV_NONE && wake_adv_counter == 0)
        return;                     /* already saying exactly that */
    wake_adv_code = WAKE_ADV_NONE;
    wake_adv_counter = 0;
    /* On the air at once rather than at the next periodic rebuild, which is
     * minutes away. */
    adv_refresh();
}

void adv_refresh(void)
{
    set_adv_data(last_battery_mv);
}

void set_adv_data(uint16_t battery_mv)
{
    last_battery_mv = battery_mv;
    ble_adv_data.len_cap = 2;
    ble_adv_data.type_cap = 1;
    ble_adv_data.capabilities_cap = 5;
    /* 1. Prepare OEPL Manufacturer Specific Data Struct */
    ble_adv_data.len = sizeof(struct BleAdvDataStruct) - 4;
    ble_adv_data.type = 0xFF;
    ble_adv_data.manu_id = 0x1337;
    ble_adv_data.version = 2;
    ble_adv_data.hw_type = settings.oepl_hw_type;
    ble_adv_data.fw_version = FIRMWARE_VERSION;
    ble_adv_data.capabilities = get_capabilities();
    ble_adv_data.battery_mv = battery_mv;
    ble_adv_data.temperature = temperature_measure_celsius();
    ble_adv_data.counter++;
    /* What the panel is showing and why the tag last started, see drawing.h
     * and the wake-up reason byte in peripheral_app.h. */
    ble_adv_data.img_crc = shown_image_crc;
    ble_adv_data.wake_reason = wake_reason_adv_byte();

    /* 2. Set Advertising Data: Flags + Local Name Complete
     * Use g_ble_rand_addr (our persistent random address) for the device name. */
    sprintf((char *)device_name, "RTL_%02X%02X%02X",
            g_ble_rand_addr[2], g_ble_rand_addr[1], g_ble_rand_addr[0]);

    uint8_t adv_data_buf[31];
    uint8_t adv_len = 0;

    /* Local Name Complete */
    adv_data_buf[adv_len++] = 12;
    adv_data_buf[adv_len++] = 0x09; // GAP_ADTYPE_LOCAL_NAME_COMPLETE
    memcpy(&adv_data_buf[adv_len], device_name, 10);
    adv_data_buf[adv_data_buf[0]] = 0;
    adv_len += 11;

    le_adv_set_param(GAP_PARAM_ADV_DATA, sizeof(struct BleAdvDataStruct), (void *)&ble_adv_data); // adv_len, adv_data_buf);

    /* 3. Set Scan Response Data: OEPL Struct only */
    le_adv_set_param(GAP_PARAM_SCAN_RSP_DATA, adv_len, adv_data_buf);

    /* 4. Update if advertising */
    if (gap_dev_state.gap_adv_state == GAP_ADV_STATE_ADVERTISING)
    {
        le_adv_update_param();
    }
}

/**
 * @brief    Update advertising data at runtime
 * @param[in] p_data  Pointer to the new advertising data
 * @param[in] len     Length of the new advertising data
 * @return   Indicates the function call is successful or not
 */
bool app_update_adv_data(uint8_t *p_data, uint8_t len)
{
    if (len > GAP_MAX_ADV_LEN)
    {
        printf("app_update_adv_data: len %d too long\n", len);
        return false;
    }

    T_GAP_CAUSE cause = le_adv_set_param(GAP_PARAM_ADV_DATA, len, p_data);
    if (cause == GAP_CAUSE_SUCCESS)
    {
        /* Only call update if we are already advertising.
           If not advertising, the new data will be used when le_adv_start() is called. */
        if (gap_dev_state.gap_adv_state == GAP_ADV_STATE_ADVERTISING)
        {
            cause = le_adv_update_param();
            if (cause == GAP_CAUSE_SUCCESS)
            {
                return true;
            }
            else
            {
                printf("le_adv_update_param failed: 0x%x\n", cause);
            }
        }
        else
        {
            return true; /* Success, data set for next start */
        }
    }
    else
    {
        printf("le_adv_set_param failed: 0x%x\n", cause);
    }
    return false;
}

void app_handle_gap_msg(T_IO_MSG *p_gap_msg);
/**
 * @brief    All the application messages are pre-handled in this function
 * @note     All the IO MSGs are sent to this function, then the event handling
 *           function shall be called according to the MSG type.
 * @param[in] io_msg  IO message data
 * @return   void
 */
void app_handle_io_msg(T_IO_MSG io_msg)
{
    uint16_t msg_type = io_msg.type;

    switch (msg_type)
    {
    case IO_MSG_TYPE_BT_STATUS:
        app_handle_gap_msg(&io_msg);
        break;

    case IO_MSG_TYPE_DRAW:
        /* BLE ACK was already sent before this message was posted.
         * Now do the data transfer + trigger refresh (non-blocking). */
        drawImageAtAddress(io_msg.u.param, (uint8_t)io_msg.subtype);
        os_timer_start(&epd_poll_timer);
        break;

    case IO_MSG_TYPE_EPD_POLL:
    {
        bool done = g_epd_refreshing && epd_refresh_done();
        if (done)
        {
            os_timer_stop(&epd_poll_timer);
            /* The panel has finished drawing, so what the advertisement says
             * about the image on it is now true. Rebuilt here rather than in
             * the draw path: the EPD is asleep, nothing is timing critical,
             * and waiting for the periodic rebuild would leave the old image
             * version on the air for minutes - long enough for a receiver to
             * decide the tag is not showing its content and send it again. */
            adv_refresh();
        }
#if EPD_HAS_DEEPSLEEP
        if (ds_state == DS_WAIT_EPD || ds_state == DS_DRAWING)
            deepsleep_epd_poll(done || !g_epd_refreshing);
#endif
        break;
    }

    case IO_MSG_TYPE_LOG_PUSH:
        log_stream_push();
        break;

    case IO_MSG_TYPE_NFC_WAKE:
        nfc_handle_wake();
        break;

    case IO_MSG_TYPE_ADV_BURST_END:
        adv_burst_end();
        break;


    case IO_MSG_TYPE_OTA_APPLY:
        /* Stop advertising and EPD poll timer before overwriting flash. */
        os_timer_stop(&epd_poll_timer);
        le_adv_stop();
        printf("OTA: starting apply fw_size=%lu\n",
               (unsigned long)io_msg.u.param);
        ota_apply(io_msg.u.param); /* does not return on success */
        /* Error path: ota_apply returned after showing error screen. */
        os_timer_start(&epd_poll_timer);
        break;

    default:
        break;
    }
}

/**
 * @brief    Handle msg GAP_MSG_LE_DEV_STATE_CHANGE
 * @note     All the gap device state events are pre-handled in this function.
 *           Then the event handling function shall be called according to the new_state
 * @param[in] new_state  New gap device state
 * @param[in] cause GAP device state change cause
 * @return   void
 */
void app_handle_dev_state_evt(T_GAP_DEV_STATE new_state, uint16_t cause)
{
    APP_PRINT_INFO3("app_handle_dev_state_evt: init state %d, adv state %d, cause 0x%x",
                    new_state.gap_init_state, new_state.gap_adv_state, cause);
    if (gap_dev_state.gap_init_state != new_state.gap_init_state)
    {
        if (new_state.gap_init_state == GAP_INIT_STATE_STACK_READY)
        {
            APP_PRINT_INFO0("GAP stack ready");
            /* Create the EPD busy-poll timer (200 ms, repeating). */
            os_timer_create(&epd_poll_timer, "epd_poll", 0, 200, true, epd_poll_timer_cb);
            /* Measure battery once here so we can pass it to both the boot screen
             * and the first advertising packet without measuring twice. */
            uint16_t vbat = battery_measure_mv();
    ble_addr_early_init();
            /* Show the boot screen and start polling for refresh completion. */
            boot_screen_draw(g_ble_rand_addr, vbat);
            os_timer_start(&epd_poll_timer);
            set_adv_data(vbat);
            le_adv_start();
        }
    }

    if (gap_dev_state.gap_adv_state != new_state.gap_adv_state)
    {
        if (new_state.gap_adv_state == GAP_ADV_STATE_IDLE)
        {
            /* A connection also stops advertising. Do not start it again
             * here; the disconnect path does that, and applies a pending
             * interval first. */
            if (adv_reconfig_pending &&
                gap_conn_state != GAP_CONN_STATE_CONNECTED &&
                new_state.gap_adv_sub_state != GAP_ADV_TO_IDLE_CAUSE_CONN)
            {
                adv_apply_interval();
                set_adv_data(last_battery_mv);
                adv_reconfig_pending = 0;
                le_adv_start();
            }
            if (new_state.gap_adv_sub_state == GAP_ADV_TO_IDLE_CAUSE_CONN)
            {
                APP_PRINT_INFO0("GAP adv stoped: because connection created");
            }
            else
            {
                APP_PRINT_INFO0("GAP adv stoped");
            }
        }
        else if (new_state.gap_adv_state == GAP_ADV_STATE_ADVERTISING)
        {
            APP_PRINT_INFO0("GAP adv start");
        }
    }

    gap_dev_state = new_state;
}

/**
 * @brief    Handle msg GAP_MSG_LE_CONN_STATE_CHANGE
 * @note     All the gap conn state events are pre-handled in this function.
 *           Then the event handling function shall be called according to the new_state
 * @param[in] conn_id Connection ID
 * @param[in] new_state  New gap connection state
 * @param[in] disc_cause Use this cause when new_state is GAP_CONN_STATE_DISCONNECTED
 * @return   void
 */
void app_handle_conn_state_evt(uint8_t conn_id, T_GAP_CONN_STATE new_state, uint16_t disc_cause)
{
    APP_PRINT_INFO4("app_handle_conn_state_evt: conn_id %d old_state %d new_state %d, disc_cause 0x%x",
                    conn_id, gap_conn_state, new_state, disc_cause);
    switch (new_state)
    {
    case GAP_CONN_STATE_DISCONNECTED:
    {
        if ((disc_cause != (HCI_ERR | HCI_ERR_REMOTE_USER_TERMINATE)) && (disc_cause != (HCI_ERR | HCI_ERR_LOCAL_HOST_TERMINATE)))
        {
            APP_PRINT_ERROR1("app_handle_conn_state_evt: connection lost cause 0x%x", disc_cause);
        }

        idle_watch_stop();
        /* Never left running for whoever connects next. */
        log_stream_enable(0);
        /* Do NOT stop a running LED pattern here: the OEPL gateway disconnects
         * right after the ACK of BLE_CMD_SET_LED, so the pattern must keep
         * running on its own until it finishes, mode=0 arrives, or LED_CAP_MS
         * expires. */

        /* Last step of a reboot over BLE: the link is down, either because
         * the client hung up after reading its ACK - the normal case - or
         * because reboot_hang_up() ended it here. Does not return. */
        if (reboot_state != REBOOT_IDLE)
        {
            hangup_finish();
            break;              /* deep sleep: do not advertise again */
        }

        if (adv_reconfig_pending)
        {
            adv_apply_interval();
            set_adv_data(last_battery_mv);
            adv_reconfig_pending = 0;
        }
        le_adv_start();
    }
    break;

    case GAP_CONN_STATE_CONNECTED:
    {
        uint16_t conn_interval;
        uint16_t conn_latency;
        uint16_t conn_supervision_timeout;
        uint8_t remote_bd[6];
        T_GAP_REMOTE_ADDR_TYPE remote_bd_type;

        le_get_conn_param(GAP_PARAM_CONN_INTERVAL, &conn_interval, conn_id);
        le_get_conn_param(GAP_PARAM_CONN_LATENCY, &conn_latency, conn_id);
        le_get_conn_param(GAP_PARAM_CONN_TIMEOUT, &conn_supervision_timeout, conn_id);
        le_get_conn_addr(conn_id, remote_bd, &remote_bd_type);
        APP_PRINT_INFO5("GAP_CONN_STATE_CONNECTED:remote_bd %s, remote_addr_type %d, conn_interval 0x%x, conn_latency 0x%x, conn_supervision_timeout 0x%x",
                        TRACE_BDADDR(remote_bd), remote_bd_type,
                        conn_interval, conn_latency, conn_supervision_timeout);
        /* Watch for a client that connects and then forgets about the tag. */
        idle_watch_start();
    }
    break;

    default:
        break;
    }
    gap_conn_state = new_state;
}

/**
 * @brief    Handle msg GAP_MSG_LE_AUTHEN_STATE_CHANGE
 * @note     All the gap authentication state events are pre-handled in this function.
 *           Then the event handling function shall be called according to the new_state
 * @param[in] conn_id Connection ID
 * @param[in] new_state  New authentication state
 * @param[in] cause Use this cause when new_state is GAP_AUTHEN_STATE_COMPLETE
 * @return   void
 */
void app_handle_authen_state_evt(uint8_t conn_id, uint8_t new_state, uint16_t cause)
{
    APP_PRINT_INFO2("app_handle_authen_state_evt:conn_id %d, cause 0x%x", conn_id, cause);

    switch (new_state)
    {
    case GAP_AUTHEN_STATE_STARTED:
    {
        APP_PRINT_INFO0("app_handle_authen_state_evt: GAP_AUTHEN_STATE_STARTED");
    }
    break;

    case GAP_AUTHEN_STATE_COMPLETE:
    {
        if (cause == GAP_SUCCESS)
        {
            APP_PRINT_INFO0("app_handle_authen_state_evt: GAP_AUTHEN_STATE_COMPLETE pair success");
        }
        else
        {
            APP_PRINT_INFO0("app_handle_authen_state_evt: GAP_AUTHEN_STATE_COMPLETE pair failed");
        }
    }
    break;

    default:
    {
        APP_PRINT_ERROR1("app_handle_authen_state_evt: unknown newstate %d", new_state);
    }
    break;
    }
}

/**
 * @brief    Handle msg GAP_MSG_LE_CONN_MTU_INFO
 * @note     This msg is used to inform APP that exchange mtu procedure is completed.
 * @param[in] conn_id Connection ID
 * @param[in] mtu_size  New mtu size
 * @return   void
 */
void app_handle_conn_mtu_info_evt(uint8_t conn_id, uint16_t mtu_size)
{
    APP_PRINT_INFO2("app_handle_conn_mtu_info_evt: conn_id %d, mtu_size %d", conn_id, mtu_size);
}

/**
 * @brief    Handle msg GAP_MSG_LE_CONN_PARAM_UPDATE
 * @note     All the connection parameter update change  events are pre-handled in this function.
 * @param[in] conn_id Connection ID
 * @param[in] status  New update state
 * @param[in] cause Use this cause when status is GAP_CONN_PARAM_UPDATE_STATUS_FAIL
 * @return   void
 */
void app_handle_conn_param_update_evt(uint8_t conn_id, uint8_t status, uint16_t cause)
{
    switch (status)
    {
    case GAP_CONN_PARAM_UPDATE_STATUS_SUCCESS:
    {
        uint16_t conn_interval;
        uint16_t conn_slave_latency;
        uint16_t conn_supervision_timeout;

        le_get_conn_param(GAP_PARAM_CONN_INTERVAL, &conn_interval, conn_id);
        le_get_conn_param(GAP_PARAM_CONN_LATENCY, &conn_slave_latency, conn_id);
        le_get_conn_param(GAP_PARAM_CONN_TIMEOUT, &conn_supervision_timeout, conn_id);
        APP_PRINT_INFO3("app_handle_conn_param_update_evt update success:conn_interval 0x%x, conn_slave_latency 0x%x, conn_supervision_timeout 0x%x",
                        conn_interval, conn_slave_latency, conn_supervision_timeout);
    }
    break;

    case GAP_CONN_PARAM_UPDATE_STATUS_FAIL:
    {
        APP_PRINT_ERROR1("app_handle_conn_param_update_evt update failed: cause 0x%x", cause);
    }
    break;

    case GAP_CONN_PARAM_UPDATE_STATUS_PENDING:
    {
        APP_PRINT_INFO0("app_handle_conn_param_update_evt update pending.");
    }
    break;

    default:
        break;
    }
}

/**
 * @brief    All the BT GAP MSG are pre-handled in this function.
 * @note     Then the event handling function shall be called according to the
 *           subtype of T_IO_MSG
 * @param[in] p_gap_msg Pointer to GAP msg
 * @return   void
 */
void app_handle_gap_msg(T_IO_MSG *p_gap_msg)
{
    T_LE_GAP_MSG gap_msg;
    uint8_t conn_id;
    memcpy(&gap_msg, &p_gap_msg->u.param, sizeof(p_gap_msg->u.param));

    APP_PRINT_TRACE1("app_handle_gap_msg: subtype %d", p_gap_msg->subtype);
    switch (p_gap_msg->subtype)
    {
    case GAP_MSG_LE_DEV_STATE_CHANGE:
    {
        app_handle_dev_state_evt(gap_msg.msg_data.gap_dev_state_change.new_state,
                                 gap_msg.msg_data.gap_dev_state_change.cause);
    }
    break;

    case GAP_MSG_LE_CONN_STATE_CHANGE:
    {
        app_handle_conn_state_evt(gap_msg.msg_data.gap_conn_state_change.conn_id,
                                  (T_GAP_CONN_STATE)gap_msg.msg_data.gap_conn_state_change.new_state,
                                  gap_msg.msg_data.gap_conn_state_change.disc_cause);
    }
    break;

    case GAP_MSG_LE_CONN_MTU_INFO:
    {
        app_handle_conn_mtu_info_evt(gap_msg.msg_data.gap_conn_mtu_info.conn_id,
                                     gap_msg.msg_data.gap_conn_mtu_info.mtu_size);
    }
    break;

    case GAP_MSG_LE_CONN_PARAM_UPDATE:
    {
        app_handle_conn_param_update_evt(gap_msg.msg_data.gap_conn_param_update.conn_id,
                                         gap_msg.msg_data.gap_conn_param_update.status,
                                         gap_msg.msg_data.gap_conn_param_update.cause);
    }
    break;

    case GAP_MSG_LE_AUTHEN_STATE_CHANGE:
    {
        app_handle_authen_state_evt(gap_msg.msg_data.gap_authen_state.conn_id,
                                    gap_msg.msg_data.gap_authen_state.new_state,
                                    gap_msg.msg_data.gap_authen_state.status);
    }
    break;

    case GAP_MSG_LE_BOND_JUST_WORK:
    {
        conn_id = gap_msg.msg_data.gap_bond_just_work_conf.conn_id;
        le_bond_just_work_confirm(conn_id, GAP_CFM_CAUSE_ACCEPT);
        APP_PRINT_INFO0("GAP_MSG_LE_BOND_JUST_WORK");
    }
    break;

    case GAP_MSG_LE_BOND_PASSKEY_DISPLAY:
    {
        uint32_t display_value = 0;
        conn_id = gap_msg.msg_data.gap_bond_passkey_display.conn_id;
        le_bond_get_display_key(conn_id, &display_value);
        APP_PRINT_INFO1("GAP_MSG_LE_BOND_PASSKEY_DISPLAY:passkey %lu", display_value);
        le_bond_passkey_display_confirm(conn_id, GAP_CFM_CAUSE_ACCEPT);
    }
    break;

    case GAP_MSG_LE_BOND_USER_CONFIRMATION:
    {
        uint32_t display_value = 0;
        conn_id = gap_msg.msg_data.gap_bond_user_conf.conn_id;
        le_bond_get_display_key(conn_id, &display_value);
        APP_PRINT_INFO1("GAP_MSG_LE_BOND_USER_CONFIRMATION: passkey %lu", display_value);
        le_bond_user_confirm(conn_id, GAP_CFM_CAUSE_ACCEPT);
    }
    break;

    case GAP_MSG_LE_BOND_PASSKEY_INPUT:
    {
        uint32_t passkey = 888888;
        conn_id = gap_msg.msg_data.gap_bond_passkey_input.conn_id;
        APP_PRINT_INFO1("GAP_MSG_LE_BOND_PASSKEY_INPUT: conn_id %d", conn_id);
        le_bond_passkey_input_confirm(conn_id, passkey, GAP_CFM_CAUSE_ACCEPT);
    }
    break;

    case GAP_MSG_LE_BOND_OOB_INPUT:
    {
        uint8_t oob_data[GAP_OOB_LEN] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        conn_id = gap_msg.msg_data.gap_bond_oob_input.conn_id;
        APP_PRINT_INFO0("GAP_MSG_LE_BOND_OOB_INPUT");
        le_bond_set_param(GAP_PARAM_BOND_OOB_DATA, GAP_OOB_LEN, oob_data);
        le_bond_oob_input_confirm(conn_id, GAP_CFM_CAUSE_ACCEPT);
    }
    break;

    default:
        APP_PRINT_ERROR1("app_handle_gap_msg: unknown subtype %d", p_gap_msg->subtype);
        break;
    }
}
/** @} */ /* End of group PERIPH_GAP_MSG */

/** @defgroup  PERIPH_GAP_CALLBACK GAP Callback Event Handler
 * @brief Handle GAP callback event
 * @{
 */
/**
 * @brief Callback for gap le to notify app
 * @param[in] cb_type callback msy type @ref GAP_LE_MSG_Types.
 * @param[in] p_cb_data point to callback data @ref T_LE_CB_DATA.
 * @retval result @ref T_APP_RESULT
 */
T_APP_RESULT app_gap_callback(uint8_t cb_type, void *p_cb_data)
{
    T_APP_RESULT result = APP_RESULT_SUCCESS;
    T_LE_CB_DATA *p_data = (T_LE_CB_DATA *)p_cb_data;

    switch (cb_type)
    {
    case GAP_MSG_LE_DATA_LEN_CHANGE_INFO:
        APP_PRINT_INFO3("GAP_MSG_LE_DATA_LEN_CHANGE_INFO: conn_id %d, tx octets 0x%x, max_tx_time 0x%x",
                        p_data->p_le_data_len_change_info->conn_id,
                        p_data->p_le_data_len_change_info->max_tx_octets,
                        p_data->p_le_data_len_change_info->max_tx_time);
        break;

    case GAP_MSG_LE_SET_RAND_ADDR:
        printf("GAP_MSG_LE_SET_RAND_ADDR: cause 0x%x\n",
               p_data->p_le_set_rand_addr_rsp->cause);
        break;

    case GAP_MSG_LE_MODIFY_WHITE_LIST:
        APP_PRINT_INFO2("GAP_MSG_LE_MODIFY_WHITE_LIST: operation %d, cause 0x%x",
                        p_data->p_le_modify_white_list_rsp->operation,
                        p_data->p_le_modify_white_list_rsp->cause);
        break;

    case GAP_MSG_LE_ADV_UPDATE_PARAM:
        APP_PRINT_INFO0("app_gap_callback GAP_MSG_LE_ADV_UPDATE_PARAM");
        break;

    default:
        APP_PRINT_ERROR1("app_gap_callback: unhandled cb_type 0x%x", cb_type);
        break;
    }
    return result;
}
/** @} */ /* End of group PERIPH_GAP_CALLBACK */

/** @defgroup  PERIPH_SEVER_CALLBACK Profile Server Callback Event Handler
 * @brief Handle profile server callback event
 * @{
 */
/**
 * @brief    All the BT Profile service callback events are handled in this function
 * @note     Then the event handling function shall be called according to the
 *           service_id
 * @param    service_id  Profile service ID
 * @param    p_data      Pointer to callback data
 * @return   T_APP_RESULT, which indicates the function call is successful or not
 * @retval   APP_RESULT_SUCCESS  Function run successfully
 * @retval   others              Function run failed, and return number indicates the reason
 */
T_APP_RESULT app_profile_callback(T_SERVER_ID service_id, void *p_data)
{
    T_APP_RESULT app_result = APP_RESULT_SUCCESS;
    if (service_id == SERVICE_PROFILE_GENERAL_ID)
    {
        T_SERVER_APP_CB_DATA *p_param = (T_SERVER_APP_CB_DATA *)p_data;
        switch (p_param->eventId)
        {
        case PROFILE_EVT_SRV_REG_COMPLETE: // srv register result event.
            APP_PRINT_INFO1("PROFILE_EVT_SRV_REG_COMPLETE: result %d",
                            p_param->event_data.service_reg_result);
            break;

        case PROFILE_EVT_SEND_DATA_COMPLETE:
        {
            if (p_param->event_data.send_data_result.cause == GAP_SUCCESS)
            {
                APP_PRINT_INFO0("PROFILE_EVT_SEND_DATA_COMPLETE success");
            }
            else
            {
                APP_PRINT_ERROR0("PROFILE_EVT_SEND_DATA_COMPLETE failed");
            }
            /* Step 2 of a reboot over BLE: the ACK has left the tag, so the
             * link may be dropped now. Also on failure - waiting for a
             * notification that is not coming only delays the restart. */
            reboot_notify_sent();
            /* Last thing in here on purpose: the two lines above are printed
             * for every notification, including the ones carrying the log,
             * and capturing those would keep the stream fed by itself. */
            log_ring_hold(0);
        }
        break;

        default:
            break;
        }
    }
    else if (service_id == custom_srv_id)
    {
        T_CUSTOM_CALLBACK_DATA *p_custom_data = (T_CUSTOM_CALLBACK_DATA *)p_data;
        switch (p_custom_data->type)
        {
        case CUSTOM_SERVICE_WRITE_MSG:
        {
            /* Something arrived, so this connection is in use. */
            ble_conn_touch();
            if (p_custom_data->len >= 2)
            {
                uint16_t cmdId = (p_custom_data->p_value[0] << 8) | p_custom_data->p_value[1];
                /* Strip the 2-byte cmdId prefix before passing to handler */
                zb_ble_hci_cmd_handler(cmdId,
                                       p_custom_data->len - 2,
                                       p_custom_data->p_value + 2);
            }
            else
            {
                printf("WARN: RX write too short (%d)\n", p_custom_data->len);
            }
        }
        break;
        case CUSTOM_SERVICE_NOTIFY_ENABLE:
            APP_PRINT_INFO0("Custom Service Notify Enabled");
            break;
        case CUSTOM_SERVICE_NOTIFY_DISABLE:
            APP_PRINT_INFO0("Custom Service Notify Disabled");
            break;
        default:
            break;
        }
    }

    return app_result;
}

