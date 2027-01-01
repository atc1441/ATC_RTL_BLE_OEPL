/* Host-side arithmetic/flash-layout check; no RTL hardware is accessed. */
#include <assert.h>
#include <stdio.h>
#include "epd.h"
#include "eeprom.h"
#include "ota.h"

int main(void)
{
    assert(EPD_HW_TYPE == 0x2D);
    assert(EPD_WIDTH == 960 && EPD_HEIGHT == 768);
    assert(EPD_X_LAST == 0x03BF && EPD_Y_LAST == 0x02FF);
    assert(EPD_WIDTH % 8 == 0 && EPD_ROW_BYTES == 120);
    assert(EPD_BANK_COUNT == 2 && EPD_BANK_HEIGHT == 384);
    assert(EPD_BANK_Y_LAST == 0x017F && EPD_BANK_BYTES == 46080);
    assert(EPD_BANK_BYTES * EPD_BANK_COUNT == EPD_BUF_SIZE);
    assert(epd_bank_for_half(0) == EL122_FIRST_BANK);
    assert(epd_bank_for_half(1) != epd_bank_for_half(0));
    assert(epd_bank_opcode(0, 0x24) == 0x24);
    assert(epd_bank_opcode(1, 0x24) == 0xA4);
    assert(epd_bank_opcode(0, 0x26) == 0x26);
    assert(epd_bank_opcode(1, 0x26) == 0xA6);
    assert(epd_bank_opcode(1, 0x44) == 0xC4);
    assert(epd_bank_opcode(1, 0x45) == 0xC5);
    assert(epd_bank_opcode(1, 0x4E) == 0xCE);
    assert(epd_bank_opcode(1, 0x4F) == 0xCF);
    for (unsigned half=0; half<2; half++){
        unsigned start=half*EPD_BANK_HEIGHT;
        assert(epd_ram_row_for_logical_row(start) ==
               (epd_half_rotated(half) ? 383 : 0));
        assert(epd_ram_row_for_logical_row(start+383) ==
               (epd_half_rotated(half) ? 0 : 383));
    }
    assert(EPD_BUF_SIZE == 92160 && EPD_BWR_SIZE == 184320);
    assert(sizeof(struct EepromImageHeader) == 21);
    assert(EL122_IMG_SLOT_SIZE == 0x2E000);
    assert(EL122_IMG_SLOT_SIZE % EEPROM_PAGE_SIZEour == 0);
    assert(EL122_IMG_SLOT_SIZE >= EPD_BWR_SIZE + sizeof(struct EepromImageHeader));
    assert(EL122_IMG_SLOT_SIZE - EEPROM_PAGE_SIZEour <
           EPD_BWR_SIZE + sizeof(struct EepromImageHeader));
    assert(EEPROM_IMG_START + EL122_IMG_SLOT_SIZE <= OTA_EXT_START);
    assert(OTA_EXT_START / EL122_IMG_SLOT_SIZE == 1 && OTA_IMG_SLOTS_MAX == 1);
    assert(OTA_EXT_START + OTA_EXT_SIZE <= EEPROM_IMG_LEN - EEPROM_PAGE_SIZEour);
    printf("PASS: %ux%u, HW 0x%02X, row %u B, BWR %u B\n",
           EPD_WIDTH, EPD_HEIGHT, EPD_HW_TYPE, EPD_ROW_BYTES, EPD_BWR_SIZE);
    printf("PASS: 2 banks x %u rows, %u B/bank/plane, first physical bank %u\n",
           EPD_BANK_HEIGHT, EPD_BANK_BYTES, (unsigned)epd_bank_for_half(0));
    printf("PASS: header %zu B, slot 0x%lX, OTA 0x%lX..0x%lX, no overlap\n",
           sizeof(struct EepromImageHeader), (unsigned long)EL122_IMG_SLOT_SIZE,
           (unsigned long)OTA_EXT_START, (unsigned long)(OTA_EXT_START + OTA_EXT_SIZE - 1));
    return 0;
}
