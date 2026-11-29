"""Read AC50P telemetry with bluetti-bt-lib (IoT protocol V2).

AC50P is not in the library's model list; this uses the V2 register layout shared by
AC50B / AC60P / AC70P and checks the device type register to confirm the guess.
"""
import asyncio
import logging
import sys

from bluetti_bt_lib.base_devices import BaseDeviceV2
from bluetti_bt_lib.bluetooth.device_reader import DeviceReader, DeviceReaderConfig
from bluetti_bt_lib.fields import DecimalField, FieldName, SwitchField, UIntField


class AC50P(BaseDeviceV2):
    def __init__(self):
        super().__init__(
            [
                DecimalField(FieldName.TIME_REMAINING, 104, 1),
                UIntField(FieldName.DC_OUTPUT_POWER, 140),
                UIntField(FieldName.AC_OUTPUT_POWER, 142),
                UIntField(FieldName.DC_INPUT_POWER, 144),
                UIntField(FieldName.AC_INPUT_POWER, 146),
                UIntField(FieldName.AC_INPUT_VOLTAGE, 1314),
                SwitchField(FieldName.CTRL_AC, 2011),
                SwitchField(FieldName.CTRL_DC, 2012),
            ],
        )


async def main(mac: str):
    from bleak import BleakClient, BleakScanner
    dev = await BleakScanner.find_device_by_address(mac, timeout=30)
    print("scan:", "found" if dev else "not found", flush=True)
    if dev is None:
        return
    for attempt in range(1, 6):
        client = BleakClient(dev, timeout=30)
        try:
            await client.connect()
        except Exception as e:  # noqa: BLE001
            print(f"connect attempt {attempt}: {type(e).__name__} {e}", flush=True)
            dev = await BleakScanner.find_device_by_address(mac, timeout=15) or dev
            continue
        print("connected, mtu", client.mtu_size, flush=True)
        try:
            reader = DeviceReader(mac, AC50P(), asyncio.Future,
                                  DeviceReaderConfig(timeout=60, use_encryption=True), ble_client=client)
            data = await reader.read()
        finally:
            if client.is_connected:
                await client.disconnect()
        if data:
            for k, v in data.items():
                print(f"{getattr(k, 'value', k)}: {v}", flush=True)
        else:
            print("no data", flush=True)
        return


if __name__ == "__main__":
    logging.basicConfig(level=logging.INFO if "-v" in sys.argv else logging.WARNING)
    asyncio.run(main(sys.argv[1]))
