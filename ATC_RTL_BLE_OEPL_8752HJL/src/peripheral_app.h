#ifndef _PERIPHERAL_APP__
#define _PERIPHERAL_APP__

#ifdef __cplusplus
extern "C" {
#endif
/*============================================================================*
 *                              Header Files
 *============================================================================*/
#include <app_msg.h>
#include <gap_le.h>
#include <profile_server.h>
#include <stdint.h>

/** @defgroup PERIPH_APP Peripheral Application
  * @brief Peripheral Application
  * @{
  */

/*============================================================================*
 *                              Structures
 *============================================================================*/
#pragma pack(push, 1)
struct BleAdvDataStruct
{
	uint8_t len_cap;// needs to be 2
	uint8_t type_cap;// needs to be 1
	uint8_t capabilities_cap;// needs to be 5
    uint8_t len;                // Len of manufacturer data block (sizeof(struct BleAdvDataStruct) - 1)
    uint8_t type;               // Always 0xff (Manufacturer Specific)
    uint16_t manu_id;           // 0x1337 for us
    uint8_t version;
    uint16_t hw_type;
    uint16_t fw_version;
    uint16_t capabilities;
    uint16_t battery_mv;
    int8_t temperature;
    uint8_t counter;
    /* ---- appended fields ---------------------------------------------------
     * These sit behind the layout that version 2 describes, and the version
     * byte stays 2 on purpose. A receiver that only knows version 2 reads the
     * 13 manufacturer bytes it knows and ignores whatever follows, while a
     * receiver that knows these reads them because the manufacturer data is
     * three bytes longer. Raising the version byte instead would make this
     * tag disappear from every receiver that does not know the new number,
     * because those stop at the version they do not recognise.
     *
     * CAPABILITY_ADV_EXTENDED in capabilities says these two fields are
     * present, so a receiver does not have to infer it from the length. */
    uint16_t img_crc;      /* CRC16 of the image version shown on the panel */
    uint8_t wake_reason;   /* event counter : 4 | reason code : 4 */
};
#pragma pack(pop)

typedef enum
{
	EPD_CTRL_NONE = 0,
	EPD_CTRL_UC,
	EPD_CTRL_SSD,
	EPD_CTRL_ST,
	EPD_CTRL_TI,
	EPD_CTRL_UC_PRO,
	EPD_CTRL_SSD_NEW,
} CMD_CTRL_MODEL;

typedef struct Flash_pinout_struct
{
	uint16_t CS;
	uint16_t CLK;
	uint16_t MISO;
	uint16_t MOSI;
} flash_pinout_struct;

typedef struct Screen_pinout_struct
{
	uint16_t RESET;
	uint16_t DC;
	uint16_t BUSY;
	uint16_t BUSYs;
	uint16_t CS;
	uint16_t CSs;
	uint16_t CLK;
	uint16_t MOSI;
	uint16_t ENABLE;
	uint16_t ENABLE1;
	uint8_t  ENABLE_INVERT;
	uint16_t FLASH_CS;
	uint8_t  PIN_CONFIG_SLEEP;
	uint8_t  PIN_ENABLE;
	uint8_t  PIN_ENABLE_SLEEP;
} screen_pinout_struct;

typedef struct Led_pinout_struct
{
	uint16_t R;
	uint16_t G;
	uint16_t B;
	uint8_t inverted;
} led_pinout_struct;

typedef struct Nfc_pinout_struct
{
	uint16_t SDA;
	uint16_t SCL;
	uint16_t CS;
	uint16_t IRQ;
} nfc_pinout_struct;

#pragma pack(push, 1)
typedef struct
{
    uint32_t magic;
    uint32_t version;
    uint32_t len;

    uint16_t oepl_hw_type; 

    uint8_t screen_available;
    uint16_t screen_type; 
    uint16_t screen_functions; 
    uint8_t screen_w_h_inversed_ble;
    uint16_t screen_w_h_inversed;
    uint16_t screen_h;
    uint16_t screen_w;
    uint16_t screen_h_offset;
    uint16_t screen_w_offset;
    uint8_t screen_colors;
    uint8_t screen_color_black_invert;
    uint8_t screen_color_second_invert;
    uint8_t oepl_enabled;
    uint32_t oepl_wakeup_time; 
    uint8_t ble_enabled;
    uint32_t ble_wakeup_time; 

    uint8_t nfc_available; 
    uint8_t button_available; 
    uint8_t led_available; 

    uint8_t mac_address[8];
    uint8_t ble_mac_address[6];
    uint8_t ble_device_name[40];
    uint8_t ble_device_name_len;

    uint32_t saved_EEPROM_IMG_EACH;

    screen_pinout_struct *epd_pinout;
	led_pinout_struct *led_pinout;
	nfc_pinout_struct *nfc_pinout;
	flash_pinout_struct *flash_pinout;
	uint16_t ADC_pinout;
	uint16_t UART_pinout;
	screen_pinout_struct dynamic_epd_pinout;
	led_pinout_struct dynamic_led_pinout;
	nfc_pinout_struct dynamic_nfc_pinout;
	flash_pinout_struct dynamic_flash_pinout;

    uint8_t crc;
} settings_struct;
#pragma pack(pop)

/* For backward compatibility with existing code in ble_cmd_handler.c */
#define Settings settings_struct 

/*============================================================================*
 *                              Constants
 *============================================================================*/
/* One shared version for the whole repository, see
 * common/firmware_version.h (also used as the release tag) */
#include "firmware_version.h"
#define OEPL_DEVICE_NAME_LEN 11 // "RTL_" + 6 hex chars + null

/*============================================================================*
 *                              Variables
 *============================================================================*/
extern T_SERVER_ID simp_srv_id; /**< Simple ble service id*/
extern T_SERVER_ID bas_srv_id;  /**< Battery service id */
extern T_SERVER_ID custom_srv_id; /**< Custom service id */
extern settings_struct settings;
extern uint8_t device_name[OEPL_DEVICE_NAME_LEN];

/*============================================================================*
 *                              Functions
 *============================================================================*/

/**
 * @brief    Send a notification via the custom characteristic (0x1337)
 * @param[in] conn_id  Connection ID
 * @param[in] p_data   Data to send
 * @param[in] len      Data length
 * @return   true on success
 */
bool app_send_custom_notification(uint8_t conn_id, uint8_t *p_data, uint16_t len);

/**
 * @brief    Get device capabilities
 * @return   Capabilities bitmask
 */
uint16_t get_capabilities(void);

/**
 * @brief    Update advertising and scan response data
 * @param[in] battery_mv  Battery voltage in millivolts
 * @return   void
 */
void set_adv_data(uint16_t battery_mv);

/* ---- advertised wake-up reason -------------------------------------------
 * One byte: the event counter in the top nibble, the reason in the bottom
 * one. 0x00 means "nothing pending".
 *
 * Reason codes, as a receiver reads them:
 *   0  nothing pending      4  button 1       8  (re)boot
 *   1  boot                 5  button 2       9  network scan
 *   2  GPIO                 6  button 3      10  watchdog reset
 *   3  NFC                  7  failed firmware update
 *
 * This firmware reports a restart (code 8) and an NFC field detect (code 3).
 * It has no buttons. A restart is what a receiver needs to know about,
 * because the tag draws its own status screen over whatever image was on the
 * panel. Code 8 rather than code 1 is deliberate - a receiver treats 8 as a
 * state worth acting on even for a tag it is seeing for the first time, which
 * is exactly the situation after the receiver itself restarted.
 *
 * An advertisement cannot be answered, so the reason stays on the air until
 * something has acted on it. Being served over BLE is that acknowledgement:
 * the client had the tag on the line and told it what it has.
 *
 * The counter is what makes an event readable without a connection - a
 * receiver keeps the last byte per tag and acts when it changes, so the same
 * event is handled once however many advertisements carry it. It stays 0
 * here on boot. An NFC field detect increments it, so two taps in a row
 * are not the same advertisement byte. */
uint8_t wake_reason_adv_byte(void);
void wake_reason_served(void);

/* code is the low nibble (WAKE_ADV_NFC or WAKE_ADV_REBOOT). The high nibble
 * counts events since the last time a client served the tag. */
void wake_reason_set(uint8_t code);

/* Advertise at 100 ms for 10 s, then return to the normal 2 s interval. */
void adv_burst_start(void);

/* Rebuilds the advertisement payload from the current state, reusing the last
 * battery reading instead of measuring again.
 *
 * For everything that changes what the advertisement says between the
 * periodic updates, which are minutes apart: the image on the panel and the
 * wake-up reason. A receiver believes the image version a tag reports a few
 * minutes after it sent one, so an advertisement that still described the
 * previous picture would be read as "this tag is not showing its content"
 * and the image would be sent again. */
void adv_refresh(void);

/* Restarts the tag. An open connection is closed first, so the central sees
 * a disconnect instead of waiting out its supervision timeout and reporting
 * a link loss; the reset follows once the link is down. Returns in that case,
 * and does not return when there is no connection to close. */
void reboot_request(void);

/* BLE_CMD_DEEPSLEEP. On panels with EPD_HAS_DEEPSLEEP (Solum 2.8 and 7.5):
 * the same hang-up as reboot_request(), then the info screen marked DEEP
 * SLEEP, then power-down; an NFC tap or a reset brings the tag back with its
 * boot screen. Elsewhere it does nothing. Returns right away. */
void deepsleep_request(void);

/* Non-zero from the moment the tag starts going to sleep. */
uint8_t deepsleep_active(void);

/* For nfc_handle_wake(): non-zero when a deep sleep in progress has taken
 * care of the tap, which then must not restart advertising. */
uint8_t deepsleep_nfc_tap(void);

/* Resets the idle timer of an open connection: called for everything that
 * arrives from the central, so a connection that is being used is never cut.
 * See the idle timeout in peripheral_app.c. */
void ble_conn_touch(void);

/* Streams what the tag prints to the connected client as it prints it, see
 * the log ring in retarget.h. Switched on and off by BLE_CMD_LOG_STREAM and
 * switched off on its own when the connection ends, so it is never left
 * running for whoever connects next. */
/* Returns 0 when it could not be switched on (no memory for the ring). */
uint8_t log_stream_enable(uint8_t on);

/* Generate tentative random BLE address and set advertising to random type.
 * Call from app_le_gap_init() before os_sched_start(). */
void ble_addr_early_init(void);

/* Custom IO message types (user range 0x20+).
 * Sent from ble_cmd_handler to the app task so ACK and drawing are decoupled. */
#define IO_MSG_TYPE_DRAW      0x20u  /* u.param = EEPROM address, subtype = lut */
#define IO_MSG_TYPE_EPD_POLL  0x21u  /* periodic BUSY-pin check after refresh    */
#define IO_MSG_TYPE_OTA_APPLY 0x22u  /* apply staged firmware; u.param = fw_size */
#define IO_MSG_TYPE_LOG_PUSH  0x23u  /* send waiting log text to the client    */
#define IO_MSG_TYPE_NFC_WAKE  0x24u  /* NFC field detect; posted from System_Handler */
#define IO_MSG_TYPE_ADV_BURST_END 0x25u /* fast advertising window elapsed */

#define WAKE_ADV_NONE   0
#define WAKE_ADV_NFC    3
#define WAKE_ADV_REBOOT 8

/**
 * @brief    All the application messages are pre-handled in this function
 * @note     All the IO MSGs are sent to this function, then the event handling
 *           function shall be called according to the MSG type.
 * @param[in] io_msg  IO message data
 * @return   void
 */
void app_handle_io_msg(T_IO_MSG io_msg);

/**
 * @brief    All the BT Profile service callback events are handled in this function
 * @note     Then the event handling function shall be called according to the
 *           service_id.
 * @param[in] service_id  Profile service ID
 * @param[in] p_data      Pointer to callback data
 * @return   Indicates the function call is successful or not
 * @retval   result @ref T_APP_RESULT
 */
T_APP_RESULT app_profile_callback(T_SERVER_ID service_id, void *p_data);

/**
  * @brief Callback for gap le to notify app
  * @param[in] cb_type callback msy type @ref GAP_LE_MSG_Types.
  * @param[in] p_cb_data point to callback data @ref T_LE_CB_DATA.
  * @retval result @ref T_APP_RESULT
  */
T_APP_RESULT app_gap_callback(uint8_t cb_type, void *p_cb_data);

/**
 * @brief    Update advertising data at runtime
 * @param[in] p_data  Pointer to the new advertising data
 * @param[in] len     Length of the new advertising data
 * @return   Indicates the function call is successful or not
 */
bool app_update_adv_data(uint8_t *p_data, uint8_t len);


/** End of PERIPH_APP
* @}
*/


#ifdef __cplusplus
}
#endif

#endif
