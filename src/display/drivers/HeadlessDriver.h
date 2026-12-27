#ifndef HEADLESSDRIVER_H
#define HEADLESSDRIVER_H

#include "Driver.h"

// Screenless GaggiMate driver. The original headless PCB has an SD slot and
// a wired UART; the S3 Zero build is USB-powered and uses the existing BLE link.
class HeadlessDriver : public Driver {
  public:
    bool isCompatible() override { return true; }
    void init() override;
    void setBrightness(int brightness) override { (void)brightness; }
#ifdef GAGGIMATE_S3ZERO_HEADLESS
    bool supportsSDCard() override { return false; }
    bool supportsUART() override { return false; }
#else
    bool supportsSDCard() override { return true; }
    bool supportsUART() override { return true; }
    UartConf getUARTConf() override { return {UART_TX_PIN, UART_RX_PIN}; }
#endif
    bool installSDCard() override;

    static HeadlessDriver *getInstance() {
        if (instance == nullptr) {
            instance = new HeadlessDriver();
        }
        return instance;
    }

  private:
#ifndef GAGGIMATE_S3ZERO_HEADLESS
    static constexpr uint8_t SD_D0_PIN = 39;
    static constexpr uint8_t SD_CLK_PIN = 40;
    static constexpr uint8_t SD_CMD_PIN = 41;
    static constexpr uint8_t SD_D3_PIN = 42;
    // GPIO43 reaches the controller's ext4, GPIO44 its ext5.
    static constexpr uint8_t UART_TX_PIN = 43;
    static constexpr uint8_t UART_RX_PIN = 44;
#endif

    static HeadlessDriver *instance;

    HeadlessDriver() = default;
};

#endif // HEADLESSDRIVER_H
