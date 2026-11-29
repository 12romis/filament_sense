#!/usr/bin/env python3
"""FilamentSense BLE contract v2 tester (docs/shared/02_ble_contract_v2.md).

Examples:
  python tools/ble_cli.py monitor --seconds 30
  python tools/ble_cli.py get_info
  python tools/ble_cli.py get_config
  python tools/ble_cli.py set_config '{"patch":{"alerts":{"warn":250}}}'
  python tools/ble_cli.py new_spool '{"spool_id":5,"nominal":1000,"name":"eSun PLA+"}'
  python tools/ble_cli.py reprint '{"bed":60}'
  python tools/ble_cli.py history_sync '{"since":0}' --verbose
  python tools/ble_cli.py history_sync '{"since":0,"kind":"power"}' --verbose
  python tools/ble_cli.py bluetti_status

The first encrypted access triggers pairing: hold button 1 on the device for 3 s first
(pairing window), otherwise the device rejects the bond.
"""

import argparse
import asyncio
import json
import math
import struct
import sys

from bleak import BleakClient, BleakScanner

BASE = "6ab7{:04x}-cf0c-4a31-bff2-b42590dc21b7"
SERVICE = BASE.format(0x0001)
STATE = BASE.format(0x0010)
PRINTER = BASE.format(0x0011)
POWER = BASE.format(0x0012)
CMD = BASE.format(0x0020)
EVT = BASE.format(0x0021)
HISTORY = BASE.format(0x0030)
DIS_SOFTWARE_REV = "00002a28-0000-1000-8000-00805f9b34fb"

SPOOL_STATES = ["none", "active", "removed", "suspect_new", "finished"]
PRINTER_STATES = ["unknown", "idle", "prepare", "running", "pause", "finish", "failed", "offline"]
FLAGS = ["weight_valid", "weight_stable", "during_print", "env_valid", "wifi_up", "printer_link",
         "time_synced", "calibrated", "filament_known", "filament_present", "pairing_window",
         "config_incomplete", "spool_plausible", "cloud_link", "power_on_battery", "power_link"]
POWER_FLAGS = ["grid", "charging", "ac_on", "dc_on", "on_battery", "fresh", "enabled"]


def decode_power(data: bytes) -> dict:
    if len(data) != 16 or data[0] != 1:
        return {"error": f"unexpected POWER ({len(data)} bytes)"}
    _v, soc, ac_in, dc_in, ac_out, dc_out, grid, runtime, flags, age = struct.unpack("<BBHHHHHHBB", data)
    return {"soc": soc, "in_w": {"ac": ac_in, "dc": dc_in}, "out_w": {"ac": ac_out, "dc": dc_out},
            "grid_v": grid / 10, "runtime_min": runtime, "age_min": age,
            "flags": [n for i, n in enumerate(POWER_FLAGS) if flags & (1 << i)]}


def decode_state(data: bytes) -> dict:
    if len(data) != 44 or data[0] != 1:
        return {"error": f"unexpected STATE ({len(data)} bytes, version {data[0] if data else None})"}
    (ver, spool, flags, gross, remaining, consumed, tol, _res, spool_id, baseline_ts, temp, hum, pres,
     pstate, cmdstate, device_ts, uptime) = struct.unpack("<BBHfffHHIIhHHBBII", data)
    def num(v):
        return None if math.isnan(v) else round(v, 1)
    return {
        "spool_state": SPOOL_STATES[spool] if spool < len(SPOOL_STATES) else spool,
        "flags": [name for i, name in enumerate(FLAGS) if flags & (1 << i)],
        "gross_g": num(gross), "remaining_g": num(remaining), "consumed_g": num(consumed), "tol_g": tol,
        "spool_id": spool_id, "baseline_ts": baseline_ts,
        "temp_c": None if temp == -32768 else temp / 100, "humidity": hum / 100, "pressure_hpa": pres / 10,
        "printer": PRINTER_STATES[pstate] if pstate < len(PRINTER_STATES) else pstate,
        "printer_cmd": cmdstate, "device_ts": device_ts, "uptime_s": uptime,
    }


def decode_history_frame(frame: bytes):
    """Contract v2 §7: [type][count][chunk_seq u16] + count × 24-byte records."""
    if len(frame) < 4:
        return None, []
    ftype, count, chunk = frame[0], frame[1], struct.unpack_from("<H", frame, 2)[0]
    records = []
    for i in range(count):
        off = 4 + i * 24
        ts, spool, gross, rem, temp, hum, pres, flags = struct.unpack_from("<IIfhhHHB", frame, off)
        records.append({
            "ts": ts, "spool_id": spool, "gross_g": None if math.isnan(gross) else round(gross, 1),
            "remaining_g": None if rem == -32768 else rem,
            "temp_c": None if temp == -32768 else temp / 100, "humidity": hum / 100, "pressure_hpa": pres / 10,
            "flags": flags,
        })
    return (ftype, chunk), records


class EvtReassembler:
    def __init__(self):
        self.msg_id = None
        self.buf = bytearray()

    def push(self, frame: bytes):
        if len(frame) < 2:
            return None
        more, msg_id = frame[0] & 1, frame[1]
        if msg_id != self.msg_id:
            self.msg_id, self.buf = msg_id, bytearray()
        self.buf += frame[2:]
        if more:
            return None
        self.msg_id = None
        try:
            return json.loads(self.buf.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as e:
            return {"error": f"bad EVT message: {e}", "raw": self.buf.decode("utf-8", "replace")}


async def find(name: str, address: str | None):
    if address:
        return address
    print(f"scanning for {name}...", file=sys.stderr)
    dev = await BleakScanner.find_device_by_filter(
        lambda d, adv: (adv.local_name == name) or SERVICE in (adv.service_uuids or []), timeout=15)
    if dev is None:
        sys.exit("device not found")
    return dev


async def run(args):
    target = await find(args.name, args.address)
    responses: asyncio.Queue = asyncio.Queue()
    evt = EvtReassembler()

    def on_state(_, data: bytearray):
        print("STATE", json.dumps(decode_state(bytes(data)), ensure_ascii=False))

    history = {"records": 0, "done": asyncio.Event()}

    def on_history(_, data: bytearray):
        header, records = decode_history_frame(bytes(data))
        if header is None:
            return
        ftype, chunk = header
        if ftype == 2:
            print(f"HISTORY end: {chunk} frames, {history['records']} records")
            history["done"].set()
            return
        history["records"] += len(records)
        if args.verbose:
            for r in records:
                print("HISTORY", json.dumps(r))

    def on_printer(_, data: bytearray):
        print("PRINTER", data.decode("utf-8", "replace"))

    def on_power(_, data: bytearray):
        print("POWER", json.dumps(decode_power(bytes(data)), ensure_ascii=False))

    def on_evt(_, data: bytearray):
        msg = evt.push(bytes(data))
        if msg is None:
            return
        if "seq" in msg:
            responses.put_nowait(msg)
        else:
            print("EVT", json.dumps(msg, ensure_ascii=False))

    async with BleakClient(target, timeout=40) as client:
        print(f"connected, mtu={client.mtu_size}", file=sys.stderr)
        try:
            proto = (await client.read_gatt_char(DIS_SOFTWARE_REV)).decode()
            print(f"protocol: {proto}", file=sys.stderr)
        except Exception as e:  # DIS is optional for the tester
            print(f"DIS read failed: {e}", file=sys.stderr)
        # EVT first so command responses are never missed (contract v2 §9).
        await client.start_notify(EVT, on_evt)
        await client.start_notify(STATE, on_state)
        await client.start_notify(PRINTER, on_printer)
        await client.start_notify(HISTORY, on_history)
        try:
            await client.start_notify(POWER, on_power)
        except Exception as e:  # firmware before F8
            print(f"no POWER characteristic: {e}", file=sys.stderr)

        if args.command == "monitor":
            await asyncio.sleep(args.seconds)
            return

        payload = json.loads(args.json) if args.json else {}
        payload.update({"seq": 1, "cmd": args.command})
        data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        await client.write_gatt_char(CMD, data, response=True)
        try:
            reply = await asyncio.wait_for(responses.get(), timeout=args.timeout)
            print(json.dumps(reply, ensure_ascii=False, indent=2))
            if args.command == "history_sync" and reply.get("ok"):
                await asyncio.wait_for(history["done"].wait(), timeout=300)
        except asyncio.TimeoutError:
            print("no response", file=sys.stderr)
        await asyncio.sleep(args.linger)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("command", help="contract v2 command (get_info, new_spool, ...) or 'monitor'")
    p.add_argument("json", nargs="?", help="command arguments as a JSON object")
    p.add_argument("--name", default="FilamentSense")
    p.add_argument("--address", help="skip scanning")
    p.add_argument("--timeout", type=float, default=25.0, help="seconds to wait for the response")
    p.add_argument("--seconds", type=float, default=30.0, help="monitor duration")
    p.add_argument("--linger", type=float, default=1.0, help="keep listening after the response")
    p.add_argument("--verbose", action="store_true", help="print every history record")
    asyncio.run(run(p.parse_args()))


if __name__ == "__main__":
    main()
