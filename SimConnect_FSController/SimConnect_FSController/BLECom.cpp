#include "BLECom.hpp"

#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Security.Cryptography.h>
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

    uint64_t bleAddress = MAC_ADDRESS;

    BluetoothLEDevice device = BluetoothLEDevice::FromBluetoothAddressAsync(bleAddress).get();
    if (!device) {
        throw std::runtime_error("Device not found");
    }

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
    write_chara = charResult.Characteristics().GetAt(0);
    if ((write_chara.CharacteristicProperties() & GattCharacteristicProperties::WriteWithoutResponse) != GattCharacteristicProperties::WriteWithoutResponse) {
        throw std::runtime_error("Target characteristic does not have write_without_response");
    }
}
void BLECom::write_data(uint8_t* buf, uint8_t* buf_end) {
    GattWriteResult writeResult = write_chara.WriteValueWithResultAsync(winrt::Windows::Security::Cryptography::CryptographicBuffer::CreateFromByteArray(array_view(buf, buf_end)), GattWriteOption::WriteWithoutResponse).get();
    if (writeResult.Status() != GattCommunicationStatus::Success) {
        throw std::runtime_error("Fail to write:" + std::to_string(static_cast<int>(writeResult.Status())) + std::to_string(writeResult.ProtocolError().GetUInt8()));
    }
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
