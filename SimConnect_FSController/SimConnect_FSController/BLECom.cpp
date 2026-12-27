#include "BLECom.hpp"

#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <cstdio>
#include <iostream>
#include <stdexcept>

#define MAC_ADDRESS 0xb4e62dd7cb9f //BLE‚ÌMACƒAƒhƒŒƒXb4:e6:2d:d7:cb:9f
#define SERVICE_UUID "da21bd9b-a938-4f3c-9cda-63c426d0548f"
#define CHARACTERISTIC_UUID "da21bd9c-a938-4f3c-9cda-63c426d0548f"

using namespace winrt;
using namespace Windows::Foundation;
using namespace Windows::Devices::Bluetooth;
using namespace Windows::Devices::Bluetooth::GenericAttributeProfile;
using namespace Windows::Storage::Streams;


BLECom::BLECom() {
    init_apartment();
}

BLECom::~BLECom() {
    if (device) {
        device.ConnectionStatusChanged(status_token);
        device.Close();
    }
}

void BLECom::poll() {
    if (device)
        return;
    try {
        device = BluetoothLEDevice::FromBluetoothAddressAsync(MAC_ADDRESS).get();
    } catch (const winrt::hresult_error&) {
        device = nullptr;
    }
    if (!device) {
        if (!not_found_logged)
            printf("Device not found. Pair it in the Windows settings.\n");
        not_found_logged = true;
        return;
    }
    status_token = device.ConnectionStatusChanged([this](const BluetoothLEDevice& d, const IInspectable&) {
        const bool now_connected = d.ConnectionStatus() == BluetoothConnectionStatus::Connected;
        printf(now_connected ? "BLE connected\n" : "BLE disconnected\n");
        if (now_connected)
            ++connections;
    });
    if (device.ConnectionStatus() == BluetoothConnectionStatus::Connected) {
        printf("BLE connected\n");
        ++connections;
    } else {
        printf("BLE not connected. Waiting for the controller.\n");
    }
}

bool BLECom::connected() {
    return device && device.ConnectionStatus() == BluetoothConnectionStatus::Connected;
}

GattCharacteristic BLECom::find_characteristic() {
    winrt::guid targetServiceUuid = winrt::guid(SERVICE_UUID);
    GattDeviceServicesResult serviceResult = device.GetGattServicesForUuidAsync(targetServiceUuid).get();
    if (serviceResult.Status() != GattCommunicationStatus::Success) {
        throw std::runtime_error("Fail to get service:" + std::to_string(static_cast<int>(serviceResult.Status())) + std::to_string(serviceResult.ProtocolError().GetUInt8()));
    }
    if (serviceResult.Services().Size() != 1) {
        throw std::runtime_error("Unexpected number of target service:" + std::to_string(serviceResult.Services().Size()));
    }
    GattDeviceService service = serviceResult.Services().GetAt(0);

    GattCharacteristicsResult charResult = service.GetCharacteristicsForUuidAsync(winrt::guid(CHARACTERISTIC_UUID)).get();
    if (charResult.Status() != GattCommunicationStatus::Success) {
        throw std::runtime_error("Fail to get characteristic" + std::to_string(static_cast<int>(charResult.Status())) + std::to_string(charResult.ProtocolError().GetUInt8()));
    }
    if (charResult.Characteristics().Size() != 1) {
        throw std::runtime_error("Unexpected number of target characteristic:" + std::to_string(charResult.Characteristics().Size()));
    }
    GattCharacteristic chara = charResult.Characteristics().GetAt(0);
    if ((chara.CharacteristicProperties() & GattCharacteristicProperties::WriteWithoutResponse) != GattCharacteristicProperties::WriteWithoutResponse) {
        throw std::runtime_error("Target characteristic does not have write_without_response");
    }
    return chara;
}

bool BLECom::write_data(uint8_t* buf, uint8_t* buf_end) {
    if (!connected())
        return false;
    try {
        if (!write_chara)
            write_chara = find_characteristic();
        GattWriteResult writeResult = write_chara.WriteValueWithResultAsync(winrt::Windows::Security::Cryptography::CryptographicBuffer::CreateFromByteArray(array_view(buf, buf_end)), GattWriteOption::WriteWithoutResponse).get();
        if (writeResult.Status() == GattCommunicationStatus::Success)
            return true;
        printf("Fail to write:%d\n", static_cast<int>(writeResult.Status()));
    } catch (const std::exception& e) {
        printf("%s\n", e.what());
    } catch (const winrt::hresult_error& e) {
        printf("BLE error:0x%08x\n", static_cast<unsigned>(e.code()));
    }
    write_chara = nullptr;
    return false;
}

void test() {
    try {
        BLECom com;
        uint8_t buf[16];
        *(uint32_t*)buf = 0x12345678;
        //com.write_data(buf, 4);
    } catch (const std::runtime_error& e) {
        std::cerr << e.what() << std::endl;
    }
	//TODO: RequestData‚Æ“‡
}
