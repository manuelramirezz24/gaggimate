#ifndef AMOLEDDISPLAYDRIVER_H
#define AMOLEDDISPLAYDRIVER_H
#include "Driver.h"
#include <display/drivers/AmoledDisplay/Amoled_DisplayPanel.h>

class AmoledDisplayDriver : public Driver {
  public:
    static constexpr int VARIANT_WAVESHARE_164_V1_1 = 3;

    bool isCompatible() override;
    // Detected hw variant index for NVS caching; selectVariant restores it without probing
    int getVariant() const { return variant; }
    bool selectVariant(int variant);
    void init() override;
    void setBrightness(int brightness) override { panel->setBrightness(brightness); };
    bool supportsSDCard() override;
    bool installSDCard() override;
    bool supportsUART() override {
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
        return false; // This build connects to the controller over Bluetooth LE.
#else
        return true;
#endif
    }
    UartConf getUARTConf() override { return {UART_TX_PIN, UART_RX_PIN}; }

    static AmoledDisplayDriver *getInstance() {
        if (instance == nullptr) {
            instance = new AmoledDisplayDriver();
        }
        return instance;
    };

  private:
    bool testHw(AmoledHwConfig hwConfig);

    static AmoledDisplayDriver *instance;
    Amoled_DisplayPanel *panel = nullptr;

    AmoledHwConfig hwConfig{};
    int variant = -1;

    static constexpr uint8_t UART_TX_PIN = 43;
    static constexpr uint8_t UART_RX_PIN = 44;

    AmoledDisplayDriver() {};
};

#endif // AMOLEDDISPLAYDRIVER_H
