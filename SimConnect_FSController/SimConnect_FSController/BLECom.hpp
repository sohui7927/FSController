#pragma once

#include <atomic>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>

class BLECom {
private:
    winrt::Windows::Devices::Bluetooth::BluetoothLEDevice device{ nullptr };
    winrt::event_token status_token{};
    std::atomic<unsigned> connections{ 0 };// つながるたびに増える(通知は別スレッドから来る)
    winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCharacteristic write_chara{ nullptr };
    bool not_found_logged = false;
    winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCharacteristic find_characteristic();
public:
    BLECom();
    ~BLECom();
    void poll();// 機器をまだ得ていなければ探す
    bool connected();
    unsigned connection_count() const { return connections; }
    void drop_characteristic() { write_chara = nullptr; }// 次の書き込みで取り直す
    bool write_data(uint8_t* buf, uint8_t* buf_end);// 失敗したらfalse
};
