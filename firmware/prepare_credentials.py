"""Adapt the locally saved Windows Mesh state for the bridge build."""

import argparse
import json
import secrets
from pathlib import Path


def unicast(value):
    address = int(value, 0)
    if not 1 <= address <= 0x7FFF:
        raise argparse.ArgumentTypeError("Mesh unicast address must be in 0x0001–0x7FFF")
    return address


def key_bytes(value):
    raw = bytes.fromhex(value)
    if len(raw) != 16:
        raise ValueError("Mesh keys must be 16 bytes")
    return raw


def c_key(name, raw):
    values = ", ".join(f"0x{value:02x}" for value in raw)
    return f"static const uint8_t {name}[16] = {{ {values} }};"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("state", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--source", type=unicast, default=0x7FFE)
    parser.add_argument("--target", type=unicast)
    args = parser.parse_args()

    state = json.loads(args.state.read_text(encoding="utf-8"))
    nodes = {int(address, 0) for address in state["devices"]}
    if args.target is None and len(nodes) == 1:
        args.target = next(iter(nodes))
    if args.target not in nodes:
        parser.error("Select a provisioned lighting node from the saved state")
    if args.source in nodes or args.source == state["provisioner_addr"]:
        parser.error("Choose an unused source address for the bridge")
    if args.source < state["next_unicast"]:
        parser.error("The source overlaps the test network's allocated unicast range")

    net_key = key_bytes(state["netkey"])
    app_key = key_bytes(state["appkey"])
    net_idx = state["netkey_index"]
    app_idx = state["appkey_index"]
    iv_index = state["iv_index"]
    if not 0 <= net_idx <= 0xFFF or not 0 <= app_idx <= 0xFFF:
        parser.error("Mesh key indexes must be 12 bits")
    if not 0 <= iv_index <= 0xFFFFFFFF:
        parser.error("Invalid Mesh IV Index")

    args.output.mkdir(parents=True, exist_ok=True)
    key_path = args.output / f"bridge-{args.source:04x}.key"
    try:
        with key_path.open("x", encoding="ascii") as key_file:
            key_file.write(secrets.token_hex(16) + "\n")
    except FileExistsError:
        pass
    device_key = key_bytes(key_path.read_text(encoding="ascii").strip())

    header = args.output / "loox_credentials.h"
    temporary = header.with_suffix(".tmp")
    temporary.write_text(
        "\n".join(
            (
                "/* Local credentials. Keep this file and builds that include it private. */",
                "#include <stdint.h>",
                f"#define LOOX_NET_IDX 0x{net_idx:03X}",
                f"#define LOOX_APP_IDX 0x{app_idx:03X}",
                f"#define LOOX_IV_INDEX {iv_index}U",
                f"#define LOOX_IV_UPDATE {int(bool(state.get('iv_update', False)))}",
                f"#define LOOX_BRIDGE_ADDR 0x{args.source:04X}",
                f"#define LOOX_LIGHT_ADDR 0x{args.target:04X}",
                c_key("loox_net_key", net_key),
                c_key("loox_app_key", app_key),
                c_key("loox_dev_key", device_key),
                "",
            )
        ),
        encoding="ascii",
    )
    temporary.replace(header)
    print(f"Mesh bridge 0x{args.source:04x} controls 0x{args.target:04x}.")


if __name__ == "__main__":
    main()
