# /// script
# requires-python = ">=3.10"
# dependencies = [
#     "winrt-runtime",
#     "winrt-Windows.Devices.Bluetooth",
#     "winrt-Windows.Devices.Bluetooth.GenericAttributeProfile",
#     "winrt-Windows.Foundation",
#     "winrt-Windows.Foundation.Collections",
#     "winrt-Windows.Storage.Streams",
# ]
# ///
"""電池電圧をBLEで受け取り、CSVに記録する(Windows専用)。放電カーブの実測用。

ESP32のBattery Service(main/ble_battery.c)にある独自の電池電圧キャラクタリスティックを
購読し、Notifyが届くたびに1行書く。ESP32は10秒ごとに測って送る。

    uv run battery_log.py battery_20261201.csv
    uv run battery_log.py out.csv --address b4:e6:2d:d7:cb:9f

止めるときは Ctrl+C。CSVは1行ごとに書き出すので、途中で止めても失われない。

**PCとペアリング済みで、HIDとして接続している状態で使う。** 接続中のESP32は
アドバタイズしないので、スキャンではなくアドレスで直接開く
(PC側クライアントの BLECom.cpp と同じ方法)。

**`uv run` で実行する。** 必要なパッケージ(bleakではなく、Windows APIの薄いラッパー)は
先頭のコメントに書いてあり、uvが専用の環境に入れる。既定のPython環境は変えない。
"""
import argparse
import asyncio
import csv
import datetime
import sys
import time
import uuid

from winrt.windows.devices.bluetooth import BluetoothCacheMode, BluetoothLEDevice
from winrt.windows.devices.bluetooth.genericattributeprofile import (
    GattClientCharacteristicConfigurationDescriptorValue,
    GattCommunicationStatus,
    GattSession,
)

DEFAULT_ADDRESS = "b4:e6:2d:d7:cb:9f"  # KiCad/bringup_log.md「個体の情報」
SERVICE_UUID = uuid.UUID("0000180f-0000-1000-8000-00805f9b34fb")  # Battery Service
VOLTAGE_UUID = uuid.UUID("da21bd9d-a938-4f3c-9cda-63c426d0548f")
NO_DATA_WARN_S = 60  # ESP32は10秒周期。これだけ届かなければ警告する


def parse_mv(buf) -> int:
    data = bytes(buf)
    if len(data) != 2:
        raise ValueError(f"unexpected length {len(data)}")
    return int.from_bytes(data, "little")


async def open_characteristic(address: str):
    dev = await BluetoothLEDevice.from_bluetooth_address_async(int(address.replace(":", ""), 16))
    if dev is None:
        sys.exit(f"device {address} not found (paired?)")
    # 接続を保持させる。これが無いとWindowsが用の無いGATT接続を切ることがある
    session = await GattSession.from_device_id_async(dev.bluetooth_device_id)
    session.maintain_connection = True

    # サービスの探索はキャッシュから行う。HIDとして接続中の機器にUNCACHEDで問い合わせると、
    # Windowsは例外(デバイスがコマンドを認識できません / 致命的なエラー)を返す(実機で確認)
    svcs = await dev.get_gatt_services_for_uuid_async(SERVICE_UUID, BluetoothCacheMode.CACHED)
    if svcs.status != GattCommunicationStatus.SUCCESS or len(svcs.services) == 0:
        sys.exit(f"service not found: status={svcs.status}")
    chrs = await svcs.services[0].get_characteristics_for_uuid_async(VOLTAGE_UUID, BluetoothCacheMode.CACHED)
    if chrs.status != GattCommunicationStatus.SUCCESS or len(chrs.characteristics) == 0:
        sys.exit(f"voltage characteristic not found: status={chrs.status}. "
                 "Windows keeps the GATT table from pairing time: "
                 "remove the device in Bluetooth settings and pair it again")
    return dev, session, chrs.characteristics[0]


async def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("csv", help="出力先。既にあれば追記する")
    ap.add_argument("--address", default=DEFAULT_ADDRESS)
    args = ap.parse_args()

    dev, session, chr_ = await open_characteristic(args.address)
    loop = asyncio.get_running_loop()
    queue: asyncio.Queue = asyncio.Queue()

    def on_changed(sender, event_args):
        # WinRTのスレッドから呼ばれるので、イベントループへ渡すだけにする
        loop.call_soon_threadsafe(queue.put_nowait, bytes(event_args.characteristic_value))

    token = chr_.add_value_changed(on_changed)
    status = await chr_.write_client_characteristic_configuration_descriptor_async(
        GattClientCharacteristicConfigurationDescriptorValue.NOTIFY)
    if status != GattCommunicationStatus.SUCCESS:
        sys.exit(f"subscribe failed: status={status}")

    # 購読直後に一度読んでおく(次のNotifyまで最大10秒待たずに済む)。値の読み出しは
    # 実際に機器へ問い合わせる(UNCACHED)。失敗しても次のNotifyを待てばよいので止めない
    try:
        first = await chr_.read_value_async(BluetoothCacheMode.UNCACHED)
        if first.status == GattCommunicationStatus.SUCCESS:
            await queue.put(bytes(first.value))
    except OSError as e:
        print(f"warning: initial read failed: {e}", file=sys.stderr)

    t0 = time.monotonic()
    with open(args.csv, "a", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        if f.tell() == 0:
            w.writerow(["time", "elapsed_s", "mv"])
        print(f"logging to {args.csv} (Ctrl+C to stop)")
        try:
            while True:
                try:
                    buf = await asyncio.wait_for(queue.get(), timeout=NO_DATA_WARN_S)
                except asyncio.TimeoutError:
                    print(f"warning: no data for {NO_DATA_WARN_S} s "
                          f"(connection: {dev.connection_status})", file=sys.stderr)
                    continue
                try:
                    mv = parse_mv(buf)
                except ValueError as e:
                    print(f"warning: {e}", file=sys.stderr)
                    continue
                if mv == 0:
                    continue  # 起動直後、ESP32がまだ1回も測っていない(初期値)
                now = datetime.datetime.now().isoformat(timespec="seconds")
                elapsed = round(time.monotonic() - t0)
                w.writerow([now, elapsed, mv])
                f.flush()
                print(f"{now}  {elapsed:>6} s  {mv} mV")
        finally:
            chr_.remove_value_changed(token)
            session.close()
            dev.close()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
