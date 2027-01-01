#ifndef _RETARGET_H_
#define _RETARGET_H_

#include <stdint.h>

void        uart_print_init(void);
void        uart_puts(const char *s);
int         uart_printf(const char *fmt, ...);
const char *uart_bdaddr_str(const uint8_t *addr);

/* ---- the log, for a BLE client to read along -----------------------------
 * Everything that goes out of the UART is also kept in a small ring here, so
 * a client over BLE can follow what the tag prints without a wire to it. Off
 * until someone asks for it (BLE_CMD_LOG_STREAM) and switched off again when
 * the connection goes away, because keeping it costs a copy of every line.
 *
 * peek/drop rather than a plain read: text is only dropped once it has really
 * been sent, so a notification the stack had no room for does not lose it. */
/* Returns 0 when the log could not be switched on (no memory for it). */
uint8_t  log_ring_enable(uint8_t on);
uint8_t  log_ring_enabled(void);
void     log_ring_put(const char *s);
uint16_t log_ring_pending(void);
uint16_t log_ring_peek(char *dst, uint16_t max);
void     log_ring_drop(uint16_t n);
/* While this is set nothing is captured. Sending a line is itself logged by
 * the stack, and capturing that would be a line that sends a line. */
void     log_ring_hold(uint8_t on);

/* Redirect printf() to uart_printf() when UART_LOG_EN is enabled.
 * uart_printf() uses vsnprintf internally — no newlib FILE, no lock,
 * safe to call from any RTOS task at any time. */
#if UART_LOG_EN
  #define printf uart_printf
#endif

#endif
