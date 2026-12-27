#ifdef GAGGIMATE_HEADLESS
#include "HeadlessDriver.h"
#include <Arduino.h>
#ifndef GAGGIMATE_S3ZERO_HEADLESS
#include <SD_MMC.h>
#endif

HeadlessDriver *HeadlessDriver::instance = nullptr;

// The display drivers leave the base virtuals undefined; headless builds anchor the vtable here.
bool Driver::isCompatible() { return false; }
void Driver::init() {}
void Driver::setBrightness(int) {}
bool Driver::supportsSDCard() { return false; }
bool Driver::installSDCard() { return false; }

void HeadlessDriver::init() {
#ifndef GAGGIMATE_S3ZERO_HEADLESS
    // GPIO43 boots as the UART0 console; park it idle-high so logs never reach controller RX.
    pinMode(UART_TX_PIN, OUTPUT);
    digitalWrite(UART_TX_PIN, HIGH);
#endif
}

bool HeadlessDriver::installSDCard() {
#ifdef GAGGIMATE_S3ZERO_HEADLESS
    // The S3 Zero has no SD interface. Profiles and history stay in internal LittleFS.
    return false;
#else
    // 1-bit SD mode only uses D0; D3 doubles as chip select and has to idle high.
    pinMode(SD_D3_PIN, OUTPUT);
    digitalWrite(SD_D3_PIN, HIGH);

    SD_MMC.setPins(SD_CLK_PIN, SD_CMD_PIN, SD_D0_PIN);

    // maxOpenFiles 10: the web server serves several shot logs next to live logging and index access. [GM-90]
    if (!SD_MMC.begin("/sdcard", true, false, BOARD_MAX_SDMMC_FREQ, 10))
        return false;
    if (SD_MMC.cardType() == CARD_NONE) {
        SD_MMC.end();
        return false;
    }
    return true;
#endif
}
#endif // GAGGIMATE_HEADLESS
