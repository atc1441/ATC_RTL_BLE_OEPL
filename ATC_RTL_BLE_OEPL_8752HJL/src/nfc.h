#ifndef NFC_H
#define NFC_H

#include <stdint.h>

/* Publish settings.nfc_pinout when the panel has a field-detect pin, so the
 * advertisement sets CAPABILITY_NFC_WAKE. */
void nfc_init(void);

/* Arm the field-detect pad as a deep-sleep wake source. No-op while the
 * pin is already at the active level, so a phone left on the tag does not
 * wake the chip on every sleep cycle. */
void nfc_dlps_enter(void);

/* Restore the field-detect pad to GPIO mode after deep sleep. */
void nfc_dlps_exit(void);

/* App-task side of a field detect. Debounced, then sets wake reason 3,
 * starts a fast advertising burst, and flashes the LED when the panel has one. */
void nfc_handle_wake(void);

#endif
