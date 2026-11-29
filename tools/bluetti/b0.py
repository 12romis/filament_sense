"""B0 for the AC50P: test vectors, register dump, watch mode.

  b0.py vectors <mac> <out.json>   one session: raw frames, keys, plaintexts + register dump
  b0.py watch <mac> <minutes>      connect-read-disconnect every 20 s, print key registers
"""
import asyncio
import json
import sys
import time

import bluetti_bt_lib.bluetooth.encryption as enc
from bleak import BleakClient, BleakScanner
from bluetti_bt_lib.bluetooth.device_reader import DeviceReader, DeviceReaderConfig
from bluetti_bt_lib.registers import ReadableRegisters

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from read_ac50p import AC50P  # noqa: E402

LOG: list[dict] = []


def log(kind, **kw):
    LOG.append({"t": round(time.time(), 3), "kind": kind, **{k: (v.hex() if isinstance(v, (bytes, bytearray, memoryview)) else v) for k, v in kw.items()}})


# --- instrument the library (prototype only) ---------------------------------
_gen = enc.generate_keypair


def _gen_logged():
    pub, priv = _gen()
    log("my_keypair", priv=priv.private_numbers().private_value.to_bytes(32, "big"), pub=enc.pubkey_to_bytes(pub))
    return pub, priv


enc.generate_keypair = _gen_logged
_dec, _encr = enc.BluettiEncryption.aes_decrypt, enc.BluettiEncryption.aes_encrypt


def _dec_logged(self, data, key, iv):
    plain = _dec(self, data, key, iv)
    log("aes_decrypt", key=key, iv=iv, cipher=bytes(data), plain=plain)
    return plain


def _enc_logged(self, data, key, iv):
    out = _encr(self, data, key, iv)
    log("aes_encrypt", key=key, iv=iv, plain=bytes(data), cipher=out)
    return out


enc.BluettiEncryption.aes_decrypt = _dec_logged
enc.BluettiEncryption.aes_encrypt = _enc_logged
_chal, _pk, _acc = (enc.BluettiEncryption.msg_challenge, enc.BluettiEncryption.msg_peer_pubkey,
                    enc.BluettiEncryption.msg_key_accepted)


def _chal_logged(self, m):
    r = _chal(self, m)
    log("challenge", msg=bytes(m.buffer), reply=r, unsecure_iv=self.unsecure_aes_iv, unsecure_key=self.unsecure_aes_key)
    return r


def _pk_logged(self, m):
    r = _pk(self, m)
    log("peer_pubkey", msg=bytes(m.buffer), reply_encrypted=r)
    return r


def _acc_logged(self, m):
    _acc(self, m)
    log("key_accepted", msg=bytes(m.buffer), secure_key=self.secure_aes_key)


enc.BluettiEncryption.msg_challenge = _chal_logged
enc.BluettiEncryption.msg_peer_pubkey = _pk_logged
enc.BluettiEncryption.msg_key_accepted = _acc_logged


class LoggedClient(BleakClient):
    async def write_gatt_char(self, char, data, response=None):
        log("tx", uuid=str(getattr(char, "uuid", char)), data=bytes(data))
        return await super().write_gatt_char(char, data, response=response)

    async def start_notify(self, char, callback, **kw):
        async def wrapped(sender, data):
            log("rx", data=bytes(data))
            await callback(sender, data)
        return await super().start_notify(char, wrapped, **kw)


# --- helpers ------------------------------------------------------------------
async def connect(mac, dev):
    for attempt in range(1, 6):
        c = LoggedClient(dev, timeout=30)
        t0 = time.time()
        try:
            await c.connect()
            return c, time.time() - t0
        except Exception as e:  # noqa: BLE001
            print(f"  connect {attempt}: {type(e).__name__} {e}", flush=True)
            dev = await BleakScanner.find_device_by_address(mac, timeout=15) or dev
    return None, 0.0


async def read_raw(mac, client, ranges):
    reader = DeviceReader(mac, AC50P(), asyncio.Future, DeviceReaderConfig(timeout=90, use_encryption=True), ble_client=client)
    regs = [ReadableRegisters(a, n) for a, n in ranges]
    return await reader.read(only_registers=regs, raw=True)


def words(body: bytes):
    return [int.from_bytes(body[i:i + 2], "big") for i in range(0, len(body), 2)]


KEY = [(100, 10), (140, 10), (1300, 20), (2010, 5)]
DUMP = [(a, 10) for a in range(100, 200, 10)] + [(a, 10) for a in range(1300, 1340, 10)] + [(a, 10) for a in range(2000, 2040, 10)]


async def vectors(mac, out):
    dev = await BleakScanner.find_device_by_address(mac, timeout=30)
    if dev is None:
        sys.exit("station not found (BLUETTI app connected? too far?)")
    client, dt = await connect(mac, dev)
    if client is None:
        sys.exit("could not connect")
    t0 = time.time()
    raw = await read_raw(mac, client, DUMP)
    total = time.time() - t0
    dump = {str(a): words(b) for a, b in (raw or {}).items()}
    json.dump({"connect_s": dt, "session_s": total, "mtu": client.mtu_size, "registers": dump, "log": LOG},
              open(out, "w"), indent=1)
    print(f"connect {dt:.1f} s, handshake+{len(DUMP)} reads {total:.1f} s, {len(LOG)} log entries -> {out}")
    for a, w in dump.items():
        print(a, w)


async def watch(mac, minutes):
    end = time.time() + minutes * 60
    dev = await BleakScanner.find_device_by_address(mac, timeout=30)
    print("time      soc  r104  dcOut acOut dcIn acIn  r1314  ac dc  (poll s)", flush=True)
    while time.time() < end and dev is not None:
        t0 = time.time()
        client, _ = await connect(mac, dev)
        if client:
            raw = await read_raw(mac, client, KEY)
            if raw:
                r = {a: words(b) for a, b in raw.items()}
                soc, r104 = r[100][2], r[100][4]
                dco, aco, dci, aci = r[140][0], r[140][2], r[140][4], r[140][6]
                print(f"{time.strftime('%H:%M:%S')}  {soc:3d}  {r104:5d}  {dco:5d} {aco:5d} {dci:4d} {aci:4d}  {r[1300][14]:5d}  "
                      f"{r[2010][1]:2d} {r[2010][2]:2d}  ({time.time() - t0:.1f})", flush=True)
            else:
                print(time.strftime('%H:%M:%S'), "read failed", flush=True)
        LOG.clear()
        await asyncio.sleep(max(0.0, 20 - (time.time() - t0)))


if __name__ == "__main__":
    mode, mac = sys.argv[1], sys.argv[2]
    if mode == "vectors":
        asyncio.run(vectors(mac, sys.argv[3]))
    else:
        asyncio.run(watch(mac, float(sys.argv[3])))
