"""Commission a Häfele distributor for the bridge. Untested on hardware."""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import logging
import os
import secrets
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
# The upstream harness is a script.
sys.path.insert(0, str(REPO / "ha-bluetooth-mesh" / "phase0"))
try:
    import provision_and_toggle as phase
    from bleak import BleakScanner
    from btmesh import access
    from btmesh.bearer import UnprovisionedDevice
    from btmesh.errors import BtMeshError
    from btmesh.node import MeshNode
    from btmesh.proxy_pdu import MSG_TYPE_NETWORK_PDU
    from btmesh.pump import BearerPump
except ImportError as missing:
    raise SystemExit(f"{missing}. Use the bench environment from docs/research.md.") from None

logger = logging.getLogger("commission")

COMPANY = access.HAEFELE_COMPANY_ID
# Both were bound on the bench.
VENDOR_MODELS = (0x1000, 0x1002)
LIGHT_MODELS = (access.MODEL_GENERIC_ONOFF_SERVER, access.MODEL_LIGHT_LIGHTNESS_SERVER)
# Vendor op bytes from the bench record.
BOX_GET, BOX_SET, BOX_STATUS = 0xC6, 0xC7, 0xC9
CREDENTIAL_SET, CREDENTIAL_STATUS = 0xC1, 0xC3
# No port is configured.
BOX_EMPTY = bytes((0,))
# One entry: white strip, port 1.
WHITE_STRIP_PORT_1 = bytes((1, 0x11, 0))
# State keys this script adds.
CREDENTIAL = "local_commissioning_key"
REJOIN_PENDING = "rejoin_pending"
# A guess: the bench never timed it.
RESET_SETTLE_S = 5.0


class CommissionError(Exception):
    """This script refuses to go on."""


def vendor(op_byte: int, params: bytes = b"") -> bytes:
    return access.encode_opcode(access.vendor_opcode(op_byte, COMPANY)) + params


def vendor_reply(op_byte: int) -> int:
    return access.vendor_opcode(op_byte, COMPANY)


def entry_name(unicast: int) -> str:
    """Names a node in the upstream state."""
    return f"0x{unicast:04x}"


def known_device(state: dict, uuid: str | None) -> int | None:
    """Newest saved node, or the one named."""
    for name, entry in reversed(state["devices"].items()):
        if uuid in (None, entry["uuid"]):
            return int(name, 16)
    return None


def forget_device(state: dict, uuid: str | None) -> None:
    unicast = known_device(state, uuid)
    if unicast is None:
        return
    name = entry_name(unicast)
    del state["devices"][name]
    if state.get(REJOIN_PENDING) == name:
        del state[REJOIN_PENDING]


@contextlib.asynccontextmanager
async def mesh_session(state: dict, state_path: Path, transport, unicast: int):
    """Proxy session, after upstream's vendor_probe.py."""
    node: MeshNode | None = None

    def receive(msg_type: int, payload: bytes) -> None:
        if node is not None and msg_type == MSG_TYPE_NETWORK_PDU:
            node.handle_network_pdu(payload)

    def send(raw: bytes) -> None:
        pump.put(raw)
        # The node ignores a reused sequence number.
        state["seq"] = node.ctx.seq
        phase.save_state(state_path, state)

    target = await phase._find_proxy_target(state, transport, unicast)
    client, bearer = await phase.open_gatt_session(
        transport, target, provisioning=False, on_message=receive
    )
    pump = BearerPump(bearer, MSG_TYPE_NETWORK_PDU)
    pump.on_error = lambda error: logger.error("network TX failed: %s", error)
    node = MeshNode(
        netkey=bytes.fromhex(state["netkey"]),
        appkey=bytes.fromhex(state["appkey"]),
        iv_index=state["iv_index"],
        src_addr=state["provisioner_addr"],
        send_network_pdu=send,
        seq=state["seq"],
    )
    node.add_device(unicast, bytes.fromhex(state["devices"][entry_name(unicast)]["device_key"]))
    try:
        pump.start()
        yield node
    finally:
        await pump.stop()
        await bearer.stop()
        with contextlib.suppress(Exception):
            await client.disconnect()


def full(reply) -> bytes:
    """Access payload for the upstream parsers."""
    return access.encode_opcode(reply.opcode) + reply.params


async def config(
    node: MeshNode, unicast: int, payload: bytes, status: int, timeout: float = 10.0
) -> bytes:
    reply = await node.request(unicast, payload, status, dev_key=True, timeout=timeout)
    return full(reply)


def expect_success(what: str, status: int) -> None:
    if status:
        name = access.STATUS_NAMES.get(status, "unknown")
        raise CommissionError(f"{what} refused: {status:#04x} ({name}).")


async def add_appkey(node: MeshNode, unicast: int, state: dict) -> None:
    payload = access.config_appkey_add(
        state["netkey_index"], state["appkey_index"], bytes.fromhex(state["appkey"])
    )
    reply = await config(node, unicast, payload, access.OP_CONFIG_APPKEY_STATUS)
    expect_success("AppKey Add", access.parse_config_appkey_status(reply).status)


async def bind(node: MeshNode, unicast: int, payload: bytes, what: str) -> None:
    reply = await config(node, unicast, payload, access.OP_CONFIG_MODEL_APP_STATUS)
    expect_success(what, access.parse_config_model_app_status(reply).status)


async def read_composition(node: MeshNode, unicast: int):
    reply = await config(
        node,
        unicast,
        access.config_composition_data_get(0),
        access.OP_CONFIG_COMPOSITION_DATA_STATUS,
        timeout=15.0,
    )
    composition = access.parse_composition_data_status(reply)
    print(f"Composition: {composition.describe()}")
    return composition


def lighting_element(composition) -> int | None:
    """Index of the element with both servers."""
    for index, element in enumerate(composition.elements):
        if set(LIGHT_MODELS) <= set(element.sig_models):
            return index
    return None


async def configure_port(node: MeshNode, unicast: int, state: dict) -> None:
    for model in VENDOR_MODELS:
        payload = access.config_model_app_bind_vendor(
            unicast, state["appkey_index"], COMPANY, model
        )
        await bind(node, unicast, payload, f"Bind of vendor model {model:#06x}")
    status = vendor_reply(BOX_STATUS)
    before = (await node.request(unicast, vendor(BOX_GET), status, timeout=6)).params
    if before == WHITE_STRIP_PORT_1:
        print("Port 1 already has the white-strip profile.")
        return
    if before != BOX_EMPTY:
        raise CommissionError(f"Ports are already configured ({before.hex()}); leaving them.")
    # Unanswered: read back, never write twice.
    with contextlib.suppress(TimeoutError):
        await node.request(
            unicast, vendor(BOX_SET, WHITE_STRIP_PORT_1), status, timeout=8, retries=0
        )
    after = (await node.request(unicast, vendor(BOX_GET), status, timeout=6, retries=0)).params
    if after != WHITE_STRIP_PORT_1:
        raise CommissionError(f"The port profile reads back as {after.hex()}.")
    print("Port 1 now has the white-strip profile.")


async def install_credential(
    node: MeshNode, unicast: int, state: dict, state_path: Path
) -> None:
    # Saved first: the rejoin offers it.
    if CREDENTIAL not in state:
        state[CREDENTIAL] = secrets.token_hex(16)
        phase.save_state(state_path, state)
    payload = vendor(CREDENTIAL_SET, bytes.fromhex(state[CREDENTIAL]))
    reply = await node.request(
        unicast, payload, vendor_reply(CREDENTIAL_STATUS), timeout=7, retries=0
    )
    print(f"Credential status {reply.params.hex()}; the bench saw 01.")


async def reset_node(node: MeshNode, unicast: int) -> None:
    try:
        await node.request(
            unicast,
            access.config_node_reset(),
            access.OP_NODE_RESET_STATUS,
            dev_key=True,
            timeout=5,
            retries=0,
        )
        print("Node Reset acknowledged.")
    except TimeoutError:
        # A node may reset before answering.
        print("No Node Reset status; trying the rejoin anyway.")


async def rejoin(state: dict, state_path: Path, transport) -> int:
    """Provisions the reset node again."""
    name = state[REJOIN_PENDING]
    prior = state["devices"][name]

    # A reset node no longer beacons.
    async def at_saved_address(scanner, timeout, *, stop_on=None, stop_on_any=False):
        device = await BleakScanner.find_device_by_address(prior["address"], timeout=timeout)
        return [UnprovisionedDevice(device, bytes.fromhex(prior["uuid"]), 0)] if device else []

    # The bench passed it as Static OOB.
    again = argparse.Namespace(device_uuid=prior["uuid"], static_oob=state[CREDENTIAL])
    await asyncio.sleep(RESET_SETTLE_S)
    upstream_scan, phase.scan_unprovisioned = phase.scan_unprovisioned, at_saved_address
    try:
        unicast = await phase.provision(again, state, state_path, transport)
    finally:
        phase.scan_unprovisioned = upstream_scan
    del state["devices"][name]
    del state[REJOIN_PENDING]
    phase.save_state(state_path, state)
    return unicast


async def enable_lighting(node: MeshNode, unicast: int, element: int, state: dict) -> None:
    address = unicast + element
    for model in LIGHT_MODELS:
        payload = access.config_model_app_bind(address, state["appkey_index"], model)
        await bind(node, unicast, payload, f"Bind of model {model:#06x}")
    onoff = await node.request(
        address, access.generic_onoff_get(), access.OP_GENERIC_ONOFF_STATUS
    )
    level = await node.request(
        address, access.light_lightness_get(), access.OP_LIGHT_LIGHTNESS_STATUS
    )
    on = access.parse_generic_onoff_status(full(onoff)).present_onoff
    lightness = access.parse_light_lightness_status(full(level)).present_lightness
    print(f"Lighting element {address:#06x}: on/off {on}, lightness {lightness}.")
    if element:
        print("Not the primary element: build.ps1 cannot target it.")


async def commission(args: argparse.Namespace, state: dict, state_path: Path, transport) -> None:
    if REJOIN_PENDING in state:
        unicast = await rejoin(state, state_path, transport)
    else:
        unicast = known_device(state, args.device_uuid)
    if unicast is None:
        first = argparse.Namespace(device_uuid=args.device_uuid, static_oob=None)
        unicast = await phase.provision(first, state, state_path, transport)
    # The second pass follows the rejoin.
    for _ in range(2):
        async with mesh_session(state, state_path, transport, unicast) as node:
            await add_appkey(node, unicast, state)
            element = lighting_element(await read_composition(node, unicast))
            if element is not None:
                await enable_lighting(node, unicast, element, state)
                return
            await configure_port(node, unicast, state)
            await install_credential(node, unicast, state, state_path)
            await reset_node(node, unicast)
            state[REJOIN_PENDING] = entry_name(unicast)
            phase.save_state(state_path, state)
        unicast = await rejoin(state, state_path, transport)
    raise CommissionError("No lighting models after the rejoin.")


def device_uuid(text: str) -> str:
    value = text.replace("-", "").lower()
    if len(value) != 32 or any(digit not in "0123456789abcdef" for digit in value):
        raise argparse.ArgumentTypeError("a Device UUID has 32 hex digits")
    return value


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--state",
        type=Path,
        default=REPO / "local" / "bench" / "phase0_state.json",
        help="saved Mesh state; created when missing",
    )
    parser.add_argument(
        "--device-uuid", type=device_uuid, help="the distributor to use among several"
    )
    parser.add_argument(
        "--reprovision",
        action="store_true",
        help="forget the saved node after a factory reset",
    )
    parser.add_argument("--verbose", action="store_true", help="show frame dumps")
    return parser.parse_args()


async def run(args: argparse.Namespace, state_path: Path) -> int:
    transport = phase.LocalTransport()
    state: dict = {}
    try:
        state = phase.load_or_create_state(state_path)
        if args.reprovision:
            forget_device(state, args.device_uuid)
            phase.save_state(state_path, state)
        await transport.start()
        try:
            await commission(args, state, state_path, transport)
        finally:
            await transport.stop()
    except phase.Phase0Failure as failure:
        phase.print_diagnostic(failure.phase, failure, failure.causes)
    except (CommissionError, BtMeshError, TimeoutError, OSError) as error:
        print(f"Stopped: {error}")
    else:
        print("Done. Build the firmware next: firmware/build.ps1")
        return 0
    if REJOIN_PENDING in state:
        print("The rejoin is pending; run again to retry it.")
    return 1


def main() -> int:
    args = parse_args()
    state_path = args.state.resolve()
    state_path.parent.mkdir(parents=True, exist_ok=True)
    # The frame log holds keys.
    os.chdir(state_path.parent)
    phase.setup_logging(args.verbose)
    print("Untested: this script has never run against a distributor.")
    return asyncio.run(run(args, state_path))


if __name__ == "__main__":
    sys.exit(main())
