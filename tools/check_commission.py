"""Checks commission.py against a simulated distributor. No radio."""

import argparse
import asyncio
import importlib.util
import json
import sys
import tempfile
from contextlib import asynccontextmanager
from pathlib import Path

spec = importlib.util.spec_from_file_location(
    "commission", Path(__file__).with_name("commission.py")
)
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
phase, access = mod.phase, mod.access

from btmesh.bearer import UnprovisionedDevice  # noqa: E402
from btmesh.node import ReceivedMessage  # noqa: E402

UUID = "00112233445566778899aabbccddeeff"
BLE = "AA:BB:CC:DD:EE:FF"
WHITE = bytes((1, 0x11, 0))
REAL_PROVISION = phase.provision
REAL_SESSION = mod.mesh_session


class Device:
    address = BLE


class Distributor:
    """Behaves as the bench record describes."""

    def __init__(self, box=b"\x00"):
        self.box = box
        self.credential = None
        self.resets = 0
        self.lighting = False
        self.provisioned = False
        self.binds = []
        self.opcodes = []
        self.address_misses = 0

    def composition(self) -> bytes:
        def words(*values):
            return b"".join(value.to_bytes(2, "little") for value in values)

        def element(sig, vendor):
            models = words(*sig) + b"".join(words(0x07E9, model) for model in vendor)
            return bytes((0, 0, len(sig), len(vendor))) + models

        vendor = (0x1000, 0x100B, 0x1006, 0x1002)
        head = bytes((0,)) + words(0x07E9, 0x1510, 0x282F, 200, 3)
        if not self.lighting:
            return head + element((0x0000, 0x0002, 0x1013, 0x1200, 0x1201, 0x1202), vendor)
        return head + element((0x0000, 0x0002, 0x1000, 0x1300), vendor) + element((0x1000,), ())


class Node:
    def __init__(self, dist, unicast):
        self.dist, self.unicast = dist, unicast

    async def request(self, dst, payload, expected, *, dev_key=False, timeout=5.0, retries=1):
        opcode, params = access.parse_access(payload)
        dist = self.dist
        dist.opcodes.append(opcode)

        def reply(status, data=b""):
            assert status == expected, f"script waits for {expected:#x}, record says {status:#x}"
            return ReceivedMessage(src=dst, opcode=status, params=data)

        if opcode == 0x00:
            assert dev_key and dst == self.unicast and len(params) == 19
            return reply(0x8003, bytes((0,)) + params[:3])
        if opcode == 0x8008:
            assert dev_key and params == b"\x00"
            return reply(0x02, dist.composition())
        if opcode == 0x803D:
            assert dev_key and dst == self.unicast
            dist.binds.append(params.hex())
            return reply(0x803E, bytes((0,)) + params)
        if opcode == 0xC6E907:
            assert not dev_key and params == b""
            return reply(0xC9E907, dist.box)
        if opcode == 0xC7E907:
            assert not dev_key and retries == 0
            dist.box = params
            return reply(0xC9E907, dist.box)
        if opcode == 0xC1E907:
            assert not dev_key and len(params) == 16 and retries == 0
            dist.credential = params
            return reply(0xC3E907, b"\x01")
        if opcode == 0x8049:
            assert dev_key and params == b""
            dist.resets += 1
            dist.provisioned = False
            return reply(0x804A)
        if opcode == 0x8201:
            assert not dev_key and dist.lighting
            return reply(0x8204, b"\x00")
        if opcode == 0x824B:
            assert not dev_key and dist.lighting
            return reply(0x824E, b"\x00\x00")
        raise AssertionError(f"unexpected opcode {opcode:#x}")


def install(dist):
    @asynccontextmanager
    async def session(state, state_path, transport, unicast):
        assert dist.provisioned, "session opened on an unprovisioned node"
        assert mod.entry_name(unicast) in state["devices"]
        yield Node(dist, unicast)

    async def beacons(scanner, timeout=10.0, *, stop_on=None, stop_on_any=False):
        # A reset node shows no beacon.
        if dist.provisioned or dist.resets:
            return []
        return [UnprovisionedDevice(Device(), bytes.fromhex(UUID), 0)]

    async def provision(args, state, state_path, transport):
        wanted = bytes.fromhex(args.device_uuid) if args.device_uuid else None
        found = await phase.scan_unprovisioned(
            None, timeout=0.1, stop_on=wanted, stop_on_any=wanted is None
        )
        if not found:
            raise phase.Phase0Failure("provisioning scan", "nothing to provision", [])
        if dist.resets:
            assert args.static_oob == state[mod.CREDENTIAL]
            assert dist.credential == bytes.fromhex(args.static_oob)
            dist.lighting = dist.box == WHITE
        else:
            assert args.static_oob is None
        unicast = state["next_unicast"]
        state["devices"][f"0x{unicast:04x}"] = {
            "device_key": "11" * 16,
            "uuid": found[0].uuid.hex(),
            "address": found[0].device.address,
        }
        state["next_unicast"] = unicast + (2 if dist.lighting else 1)
        phase.save_state(state_path, state)
        dist.provisioned = True
        return unicast

    class Scanner:
        @staticmethod
        async def find_device_by_address(address, timeout=10.0):
            assert address == BLE
            if dist.address_misses:
                dist.address_misses -= 1
                return None
            return None if dist.provisioned else Device()

    mod.mesh_session = session
    mod.BleakScanner = Scanner
    mod.RESET_SETTLE_S = 0
    phase.scan_unprovisioned = beacons
    phase.provision = provision
    return beacons


ARGS = argparse.Namespace(device_uuid=None)


def check_bytes():
    assert mod.vendor(mod.BOX_GET).hex() == "c6e907"
    assert mod.vendor(mod.BOX_SET, mod.WHITE_STRIP_PORT_1).hex() == "c7e907011100"
    assert mod.vendor_reply(mod.BOX_STATUS) == 0xC9E907
    assert mod.vendor(mod.CREDENTIAL_SET, bytes(16)).hex() == "c1e907" + "00" * 16
    assert mod.vendor_reply(mod.CREDENTIAL_STATUS) == 0xC3E907
    assert mod.device_uuid("00112233-4455-6677-8899-AABBCCDDEEFF") == UUID
    print("ok  vendor bytes match the wire record")


async def check_fresh(tmp):
    dist = Distributor()
    beacons = install(dist)
    path = Path(tmp) / "fresh.json"
    state = phase.load_or_create_state(path)
    await mod.commission(ARGS, state, path, None)
    assert list(state["devices"]) == ["0x0003"], list(state["devices"])
    assert mod.REJOIN_PENDING not in state
    assert dist.box == WHITE and dist.resets == 1
    assert dist.credential.hex() == state[mod.CREDENTIAL]
    assert phase.scan_unprovisioned is beacons, "upstream scan was not restored"
    assert dist.binds == [
        "02000000e9070010",
        "02000000e9070210",
        "030000000010",
        "030000000013",
    ], dist.binds
    assert dist.opcodes == [
        0x00, 0x8008, 0x803D, 0x803D, 0xC6E907, 0xC7E907, 0xC6E907, 0xC1E907, 0x8049,
        0x00, 0x8008, 0x803D, 0x803D, 0x8201, 0x824B,
    ], [hex(op) for op in dist.opcodes]
    assert json.loads(path.read_text()) == state
    print("ok  fresh distributor is commissioned end to end")

    dist.opcodes.clear()
    await mod.commission(ARGS, state, path, None)
    assert dist.resets == 1 and dist.opcodes == [0x00, 0x8008, 0x803D, 0x803D, 0x8201, 0x824B]
    print("ok  second run on a commissioned distributor changes nothing")

    # A factory reset: same keys, new node.
    credential = state[mod.CREDENTIAL]
    reset = Distributor()
    install(reset)
    mod.forget_device(state, None)
    assert not state["devices"]
    await mod.commission(ARGS, state, path, None)
    assert list(state["devices"]) == ["0x0006"], list(state["devices"])
    assert state[mod.CREDENTIAL] == credential and reset.resets == 1
    print("ok  --reprovision path: new node, same keys and credential")


async def check_resume(tmp):
    dist = Distributor()
    install(dist)
    dist.address_misses = 1
    path = Path(tmp) / "resume.json"
    state = phase.load_or_create_state(path)
    try:
        await mod.commission(ARGS, state, path, None)
    except phase.Phase0Failure:
        pass
    else:
        raise AssertionError("the first rejoin should have failed")
    assert state[mod.REJOIN_PENDING] == "0x0002" and list(state["devices"]) == ["0x0002"]
    assert json.loads(path.read_text())[mod.REJOIN_PENDING] == "0x0002"
    await mod.commission(ARGS, state, path, None)
    assert list(state["devices"]) == ["0x0003"] and mod.REJOIN_PENDING not in state
    assert dist.resets == 1
    print("ok  failed rejoin resumes without a second reset")


async def check_refusal(tmp):
    dist = Distributor(box=bytes((1, 0x12, 3)))
    install(dist)
    path = Path(tmp) / "refuse.json"
    state = phase.load_or_create_state(path)
    try:
        await mod.commission(ARGS, state, path, None)
    except mod.CommissionError as error:
        assert "011203" in str(error)
    else:
        raise AssertionError("a foreign port configuration must stop the script")
    assert dist.resets == 0 and dist.credential is None and dist.box == bytes((1, 0x12, 3))
    assert mod.REJOIN_PENDING not in state
    print("ok  foreign port configuration is left alone")


def check_upstream():
    # The names the script takes from upstream.
    for name in ("_find_proxy_target", "open_gatt_session", "save_state", "load_or_create_state",
                 "setup_logging", "print_diagnostic", "LocalTransport", "Phase0Failure"):
        assert hasattr(phase, name), name
    import inspect
    assert list(inspect.signature(REAL_PROVISION).parameters) == ["args", "state", "state_path", "transport"]
    source = inspect.getsource(REAL_PROVISION)
    for used in ("args.device_uuid", "args.static_oob", "scan_unprovisioned(", "stop_on=", "stop_on_any="):
        assert used in source, used
    assert "args.toggle_only" not in source
    print("ok  upstream names and provision() are as expected")


async def check_session(tmp):
    """Real session code, fake radio."""
    from btmesh.node import MeshNode

    sent, events, hooks = [], [], {}

    class Bearer:
        async def send(self, msg_type, payload):
            sent.append((msg_type, payload))

        async def stop(self):
            events.append("bearer stopped")

    class Client:
        async def disconnect(self):
            events.append("disconnected")

    async def find(state, transport, unicast):
        return Device()

    async def open_session(transport, device, *, provisioning, on_message):
        assert provisioning is False
        hooks["receive"] = on_message
        return Client(), Bearer()

    real = phase._find_proxy_target, phase.open_gatt_session
    phase._find_proxy_target, phase.open_gatt_session = find, open_session
    try:
        path = Path(tmp) / "session.json"
        state = phase.load_or_create_state(path)
        state["devices"]["0x0002"] = {"device_key": "22" * 16, "uuid": UUID, "address": BLE}
        before = state["seq"]
        async with REAL_SESSION(state, path, None, 0x0002) as node:
            hooks["receive"](0x03, b"\x00")
            try:
                await node.request(
                    0x0002, mod.vendor(mod.BOX_GET), mod.vendor_reply(mod.BOX_STATUS),
                    timeout=0.2, retries=0,
                )
            except TimeoutError:
                pass
            else:
                raise AssertionError("nothing answers on the fake radio")
        assert sent and all(kind == mod.MSG_TYPE_NETWORK_PDU for kind, _ in sent), sent
        assert state["seq"] > before and json.loads(path.read_text())["seq"] == state["seq"]
        assert events == ["bearer stopped", "disconnected"], events
        # A second stack decodes what went out.
        heard = []
        peer = MeshNode(
            netkey=bytes.fromhex(state["netkey"]), appkey=bytes.fromhex(state["appkey"]),
            iv_index=state["iv_index"], src_addr=0x0002, send_network_pdu=lambda raw: None,
        )
        peer.on_message = heard.append
        peer.handle_network_pdu(sent[0][1])
        assert [(m.src, m.opcode, m.params) for m in heard] == [(0x0001, 0xC6E907, b"")], heard
    finally:
        phase._find_proxy_target, phase.open_gatt_session = real
    print("ok  real session code sends, saves the sequence, closes")


async def main():
    check_bytes()
    check_upstream()
    with tempfile.TemporaryDirectory() as tmp:
        await check_session(tmp)
        await check_fresh(tmp)
        await check_resume(tmp)
        await check_refusal(tmp)


asyncio.run(main())
