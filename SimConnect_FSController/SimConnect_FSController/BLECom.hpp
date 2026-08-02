#pragma once

#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>

class BLECom {
private:
    winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCharacteristic write_chara = NULL;
public:
    BLECom();
    void write_data(uint8_t* buf, uint8_t* buf_end);
};
