# Commissioning research and bench record

This is the research behind the bridge, as written during the work on 2026-12-08 and 2026-12-09: what was known beforehand, the staged plan, the Windows bench run that commissioned the distributor without the Häfele app, and the wire record of that run. Stages 1 and 2 are the commissioning steps a new installation repeats. Stages 3 and 4 were the plan for the firmware, and the [README](../README.md) describes what was built.

Commands run from the repository root. `local/` and `ha-bluetooth-mesh/` are created by these steps and are not part of the repository. `local/` holds keys and stays private.

## Commissioning script

`tools/commission.py` puts stages 1 and 2 below into one run. **It is untested.** It was written after the bench work, from the Python that the bench sessions ran and from the wire record, and it has never run against a distributor. Only its message bytes and its bookkeeping were checked, offline, against a simulated distributor. `tools/check_commission.py` repeats that check in the same Python environment.

Set up the Python environment with the first command block of stage 1, reset the distributor into provisioning mode, and run from the repository root:

```powershell
& (Resolve-Path 'local/bench/windows-venv/Scripts/python.exe').Path tools/commission.py
```

The script does this in order:

1. Provisions the distributor over PB-GATT, unless the saved state already holds it. `--device-uuid` picks one distributor when several are beaconing.
2. Adds the AppKey and reads the composition. If the lighting models are already there, it goes on at step 6.
3. Binds the AppKey to vendor models `0x1000` and `0x1002` and sets port 1 to the white-strip profile (`01 11 00`). It stops if another port configuration is present.
4. Writes the commissioning credential and sends Config Node Reset.
5. Provisions the distributor again at its saved Bluetooth address.
6. Binds Generic OnOff Server and Light Lightness Server and reads both states. It does not switch the light.

It can be run again after a failure, because the state file records a pending rejoin as `rejoin_pending`. If the distributor never received the reset, remove that entry from the state file by hand. After a factory reset of a commissioned distributor, run once with `--reprovision`: it forgets the saved node and keeps the network keys. The distributor then gets a new address, so build and flash the firmware again.

The console output includes the new DeviceKey, and the frame log `provision_run.log` beside the state file holds key material. Keep both private.

## Goal

The target is a locally commissioned bridge for the Häfele Connect Mesh 6-way distributor **850.00.042**. Start with one monochrome output exposed as a Dimmable Light to the existing Zigbee2MQTT coordinator. The nRF52840 handles both Zigbee and Bluetooth Mesh in the finished bridge. Use the Windows Bluetooth adapter to test the distributor before porting the proven sequence to the nRF52840.

## What is established

| Evidence | Implication |
|---|---|
| Upstream Phase 0 independently completed PB-GATT provisioning, added an AppKey and read Composition Data Page 0 on a Häfele lamp (`CID 0x07E9`, `PID 0x1510`, `VID 0x3005`). Its first composition contained vendor models `0x1000`, `0x1002`, `0x1006` and `0x100B` under company ID `0x07E9`, with no SIG OnOff or Lightness server. | The distributor's Windows bench run reported the same CID, PID and vendor model IDs, with VID `0x282F`. Both runs reached standard Mesh configuration before encountering the missing lighting servers. |
| The same lamp exposed standard lighting models after setup in the app. Upstream imported its `.connect` export and confirmed acknowledged Generic OnOff and Light Lightness control and a visible change. The current integration also reads state and sets a GATT Proxy filter to receive inbound traffic. | Use the library's existing provisioner, bearer and model clients. The integration's import route depends on earlier commissioning and does not satisfy app-free first boot. |
| The Häfele 850.00.040 remote manual, §§3.1–3.4, describes creating a mesh without the app and provisioning the distributor with six monochrome, three tunable-white or two RGB channels. The wall-switch manual documents another local provisioning mode. | The distributor family has an offline commissioning path. Whether the remote mode exposes the same SIG composition or uses the same vendor exchange as the app is unverified. |
| The v1 app configures the port through a vendor model on its Mesh network and rejoins the distributor. On the bench, Windows used this sequence directly over BLE. | The distributor exposed standard lighting models after the rejoin, and port 1 responded to acknowledged SIG OnOff and Light Lightness commands. |

[Phase 0 report](https://github.com/dasimon135/ha-bluetooth-mesh/blob/main/docs/plans/2026-07-19-phase0-report.md) · [Upstream implementation](https://github.com/dasimon135/ha-bluetooth-mesh) · [Häfele 850.00.040 remote manual](https://manualzz.com/doc/66438876/hafele-850.00.040-remote-control-operating-instructions) · [Häfele wall-switch manual](https://device.report/m/39b9c932675e1098c619048d232707bf87d9500ba13e53ab62291b6dfba024dc_optim.pdf#page=8) · [Connect Mesh network import](https://help.connect-mesh.io/docs/app/general/network/import/)

## Windows and Docker

Run the first Bluetooth Mesh bench test directly on Windows with the built-in Bluetooth adapter and Bleak. Run ADB and flash the nRF board from Windows when using its USB connection. Build and run JADX in Docker. Its release bundle is pinned and checked against the publisher's SHA-256.

The firmware build uses Nordic's `sdk-nrf-toolchain` v3.4.2 container and the Zigbee R23 add-on v1.4.1. The source files are in `firmware/`. The board target is `xiao_ble/nrf52840/sense`.

[JADX release assets](https://github.com/skylot/jadx/releases/expanded_assets/v1.5.7) · [Nordic toolchain images](https://github.com/nrfconnect/sdk-nrf/pkgs/container/sdk-nrf-toolchain) · [Zigbee add-on releases](https://github.com/nrfconnect/ncs-zigbee/releases)

### Obtain and inspect the app

Start with v1 for the older distributor and repeat for v2 if needed. The v1 APK is already available locally from the mirror listed below. For a Google Play copy, export the installed package files from an Android device with Android SDK Platform Tools and USB debugging. Write the package files and decompiled output under `local/`.

```powershell
adb devices
$looxPackage = 'de.haefele.app.connect.mesh' # v2 is de.haefele.app.connect.mesh.v2
$looxApkDir = New-Item -ItemType Directory -Force "local/apk/$looxPackage"
$looxApkPaths = adb shell pm path $looxPackage
if ($LASTEXITCODE -ne 0 -or -not $looxApkPaths) {
    throw "ADB did not find $looxPackage on the connected phone."
}
foreach ($looxLine in $looxApkPaths) {
    if ($looxLine -match '^package:(.+)$') {
        adb pull $Matches[1].Trim() $looxApkDir.FullName
        if ($LASTEXITCODE -ne 0) { throw 'APK copy failed.' }
    }
}
Get-ChildItem $looxApkDir.FullName -Filter '*.apk' | Get-FileHash -Algorithm SHA256
```

Record the app version and signing certificate with Android build tools (`apksigner verify --print-certs`). Keep any splits returned by ADB. Run the following from the project directory, substituting `base.apk` when you use a Play copy pulled with ADB.

```powershell
docker build --file Dockerfile.jadx --tag loox5-jadx:1.5.7 .
docker run --rm --network none loox5-jadx:1.5.7 --version
$looxLocal = (Resolve-Path local).Path
docker run --rm --network none --mount "type=bind,source=$looxLocal,target=/work" `
    loox5-jadx:1.5.7 -d /work/jadx-v1 /work/apk/de.haefele.app.connect.mesh/1.20.1-mirror.apk
```

Trace the add-device action through provisioning completion, model configuration and physical output setup. Record the GATT services, model IDs, direction and purpose of any vendor messages and the source of each input to cryptographic operations. Distinguish standard SIG session crypto, mesh keys generated for the owner's network, product configuration, and any separate authentication. Check resources, other splits and native library boundaries if Java code delegates the exchange. A cloud dependency requires a reachable call on the commissioning path or an observed offline failure tied to that call. App permissions and URLs alone do not establish it.

[Google Play v1](https://play.google.com/store/apps/details?id=de.haefele.app.connect.mesh) · [APKPure v1 mirror](https://apkpure.net/h%C3%A4fele-connect-mesh-v1/de.haefele.app.connect.mesh) · [Google Play v2](https://play.google.com/store/apps/details?id=de.haefele.app.connect.mesh.v2) · [ADB](https://developer.android.com/tools/adb) · [apksigner](https://developer.android.com/tools/apksigner)

## Staged implementation

### 1. Test commissioning one 850.00.042 from Windows

Use Python 3.12 or later and the upstream script with Bleak. Connect a monochrome load to one output. If the distributor already has a configuration worth preserving, record it first. To start fresh, hold the distributor's status button for at least eight seconds and release it. A flashing red LED indicates provisioning mode. Use the Windows adapter to scan for Mesh Provisioning service data `0x1827` and record the intended unit's 16-byte Device UUID.

```powershell
if (-not (Test-Path 'ha-bluetooth-mesh/.git')) {
    git clone https://github.com/dasimon135/ha-bluetooth-mesh.git
    if ($LASTEXITCODE -ne 0) { throw 'Mesh source checkout failed.' }
}
git -C ha-bluetooth-mesh rev-parse HEAD
$looxPythonPath = 'local/bench/windows-venv/Scripts/python.exe'
if (-not (Test-Path $looxPythonPath)) {
    python -m venv local/bench/windows-venv
    if ($LASTEXITCODE -ne 0) { throw 'Virtual environment creation failed.' }
    & $looxPythonPath -m pip install -e './ha-bluetooth-mesh[ble]'
    if ($LASTEXITCODE -ne 0) { throw 'BLE dependency installation failed.' }
}
$looxPython = (Resolve-Path $looxPythonPath).Path
$looxProvision = (Resolve-Path 'ha-bluetooth-mesh/phase0/provision_and_toggle.py').Path

@'
import asyncio

from bleak import BleakScanner
from btmesh.bearer import scan_unprovisioned

for beacon in asyncio.run(scan_unprovisioned(BleakScanner(), timeout=15)):
    print(beacon.uuid.hex())
'@ | & $looxPython -
if ($LASTEXITCODE -ne 0) { throw 'Bluetooth discovery failed.' }
```

After identifying the distributor's UUID, run the provisioning test from the project directory.

```powershell
$looxMeshUuid = Read-Host 'Distributor Device UUID (32 hex digits)'
if ($looxMeshUuid -notmatch '^[0-9A-Fa-f]{32}$') { throw 'Invalid Device UUID.' }
Push-Location 'local/bench'
try {
    & $looxPython $looxProvision --transport local --device-uuid $looxMeshUuid --state phase0_state.json
    if ($LASTEXITCODE -ne 0) { throw 'Commissioning test stopped. Check provision_run.log.' }
} finally {
    Pop-Location
}
```

The script attempts PB-GATT provisioning, proxy reconnect, AppKey Add, composition discovery and a standard bind and toggle. It stops at model selection if neither SIG lighting server is present. Keep the saved state and logs under `local/bench/`. For standard control retries after Provisioning Complete, reuse the state with `--toggle-only`. The script selects a model on the primary element, so use the reusable library to address the actual lighting element when it is on another element.

The bench record should include distributor CID/PID/VID, the element count reported during provisioning, the full composition, physical output mapping, and which Config and lighting requests received authenticated status. If the distributor provides PB-ADV only or stops advertising a usable GATT proxy, test the advertising bearer on the nRF52840 using Zephyr Mesh.

[Distributor reset procedure](https://s3.amazonaws.com/s3-absupply-net/pdf/hafele/operation-manual-6-way-distributor-hafele-connect-mesh.pdf#page=9) · [Upstream provision-and-toggle script](https://github.com/dasimon135/ha-bluetooth-mesh/blob/main/phase0/provision_and_toggle.py) · [Zephyr Mesh Shell](https://docs.zephyrproject.org/latest/services/connectivity/bluetooth/api/mesh/shell.html)

### 2. Prove commissioning and control without the app

The Windows bench used the following sequence with the white strip connected to port 1.

1. Bind the bench AppKey to Häfele's Box Configuration Server (`0x07E9:0x1002`). Read the configuration with vendor opcode `0xC6` and expect status `0xC9`. On this distributor the initial status payload `00` meant zero entries.
2. Set the port profile with vendor opcode `0xC7`, then read it back. The payload `01 11 00` means one entry, the white-strip profile, and zero-based port index 0. Keep distinct entries for any other configured outputs.
3. Follow the app's rejoin sequence. The bench installed a freshly generated local commissioning credential via the vendor model, then sent the standard Config Node Reset. The distributor no longer put `0x1827` service data in its advertisement, but still provided the Mesh Provisioning service at its saved Bluetooth address. The rejoin offered Blink and Push OOB with no Static OOB and completed using standard No OOB. The test did not isolate whether the credential write is required for this firmware.
4. Add the AppKey again and read the new composition. Choose the element that exposes both Generic OnOff Server and Light Lightness Server, and bind the AppKey to both. On the bench the primary element at `0x0003` exposed both. The secondary element also exposed an OnOff server.
5. Test acknowledged OnOff and Light Lightness Set and Get. The Set status can report the previous present value and the requested target while a transition is in progress. Read back the state after the transition settles.

Pass this stage when the bench client can start from an erased distributor, complete commissioning with the phone absent and internet disconnected, then read on/off and level and visibly drive the chosen output. Capture 25%, 50%, 100%, off, and on after off. Restart the distributor and bench client with saved state and repeat the reads and writes. If the vendor step remains unresolved, record the last authenticated reply and the exact missing operation before starting the firmware port.

[Häfele app manual, distributor configuration](https://academy.decorcabinets.com/wp-content/uploads/2024/08/Hafele-App.pdf#page=20) · [Upstream BLE bearer and proxy filtering](https://github.com/dasimon135/ha-bluetooth-mesh/blob/main/src/btmesh/bearer.py)

### 3. Prove the two radio roles on nRF52840

Build the Nordic Zigbee R23 Dimmable Light sample for the actual board, using `nrf52840dk/nrf52840` only for a DK. Join the existing coordinator and confirm interview, On/Off, Level Control, reads and reporting. Separately test Zephyr/Nordic Bluetooth Mesh client and provisioner features with the distributor. Check PB-GATT client support in the pinned Zephyr build. Test the advertising bearer independently. If the distributor requires GATT Proxy for runtime access, verify that the pinned SDK exposes a usable client for forwarding mesh Network PDUs before relying on it. PB-GATT provisioning and the ongoing GATT Proxy connection are separate functions.

### Keep Zigbee joined and use Bluetooth on demand

The bridge is wall-powered. Start with an always-listening Zigbee end device that stays joined while MPSL and the SoftDevice Controller schedule Bluetooth radio slots. Leave the Zigbee stack running throughout each request. An end device can expose the same Dimmable Light endpoint while leaving routing to the existing Zigbee network. Keep Bluetooth discovery idle until a Zigbee command, state refresh or explicit commissioning action needs it.

- **Advertising bearer, if the distributor supports it for control.** Send the Mesh request, listen for matching status within a bounded receive window, and retry within the request deadline. Verify that the chosen SDK allows this receive pattern. Sending the request alone cannot confirm a write or answer a read.
- **GATT Proxy bearer, if required.** Find the proxy, connect, subscribe, configure the filter, and wait for status. Keep the connection through a burst of dimming commands. Compare a short idle timeout against a quiet persistent connection. Upstream reports that reconnecting after idle adds several seconds on its setup, so cold-connect latency needs its own measurement.
- **Zigbee reception during Bluetooth activity.** Send a second Zigbee command while the first Mesh reply is pending and verify both outcomes. If BLE scanning causes missed Zigbee traffic, compare a short-poll sleepy end device, whose parent can buffer traffic for the next poll. Poll latency is part of the end-to-end result. Test local distributor changes followed by a Zigbee read. While disconnected, a GATT client cannot receive unsolicited state changes.

Record the time from the first Zigbee command after idle to visible change and confirmed status. Repeat with a warm BLE connection, overlapping Zigbee commands, explicit state queries and rapid dimming. Compare against radio-only baselines, inspect flash/RAM headroom, and verify Zigbee rejoin and Mesh recovery after power loss. Keep frequent or lengthy BLE commissioning work outside the normal command path.

[Nordic multiprotocol scheduling](https://nrfconnectdocs.nordicsemi.com/ncs/latest/nrf/protocols/multiprotocol/index.html) · [Bluetooth Mesh bearers](https://www.bluetooth.com/bluetooth-mesh-networking-primer/) · [Upstream GATT reconnect behavior](https://github.com/dasimon135/ha-bluetooth-mesh#coexistence-with-the-vendor-app-shared-keys)

[Nordic Zigbee Dimmable Light sample](https://nrfconnectdocs.nordicsemi.com/addons/ncs-zigbee/latest/samples/light_bulb/README.html) · [Nordic MPSL coexistence](https://nrfconnectdocs.nordicsemi.com/ncs/latest/nrf/protocols/multiprotocol/index.html) · [Zephyr Mesh Kconfig](https://github.com/zephyrproject-rtos/zephyr/blob/main/subsys/bluetooth/mesh/Kconfig)

### 4. Bridge a standard Zigbee endpoint

- Implement HA profile `0x0104` Dimmable Light device type `0x0101`, with the sample's Basic and Identify clusters plus On/Off `0x0006` and Level Control `0x0008`. Give the bridge its own manufacturer and model strings. Check Zigbee2MQTT's generated device support first and add a small external light definition if required.
- Translate on/off to the bound Generic OnOff client and level to Light Lightness Actual, or to the verified distributor commands from stage 2. Keep OnOff distinct from the last nonzero level. Map the valid Zigbee range `0–254` to `0–65535` without treating `0xFF` as a level. Honor the difference between plain Level Control and commands that also change on/off. Test transitions and zero-level behavior against the actual distributor.
- Queue Bluetooth Mesh work outside the Zigbee stack callback. Make state reads trigger the corresponding Mesh Get. Test whether a fresh read can be returned within the ZCL response window. If the SDK answers reads immediately, maintain a cache from confirmed Mesh status, schedule a refresh on read where supported, and report the fresh attributes when the reply arrives. Exercise the exact Zigbee2MQTT `/get` behavior before counting that path as complete. A timeout preserves the last confirmed state and marks the BLE side stale. A successful write requires a status or a verifying read.
- Persist mesh configuration, keys, IV Index, the transmit sequence reservation and the output map through power loss. Keep Zigbee and distributor reset operations independent. A local commissioning control should select the intended distributor and start the verified stage-2 sequence without a phone or network service.

End-to-end acceptance starts with erased bridge and distributor state. Commission them locally, join Zigbee2MQTT, toggle and dim from MQTT, read back a change made at the distributor when a local control is available, power-cycle each side, and confirm control recovers without repeating commissioning. Disconnect the Bluetooth side and verify the bridge does not report fabricated success. Test one output before assigning more Zigbee endpoints.

[Zigbee2MQTT support for new devices](https://www.zigbee2mqtt.io/advanced/support-new-devices/01_support_new_devices.html) · [Nordic Light Lightness Client](https://nrfconnectdocs.nordicsemi.com/ncs/latest/nrf/libraries/bluetooth/mesh/lightness_cli.html)

## Verification status

On 2026-12-08, the checksum-pinned `loox5-jadx:1.5.7` image built successfully and returned `1.5.7` with networking disabled.

The mirror's v1 APK is in `local/apk/de.haefele.app.connect.mesh/1.20.1-mirror.apk`. Its SHA-256 is `0852024a862695aeaf05d0a04065f38b041104a6a7e895224070c12fa1f99875`, matching the mirror's published checksum. Its manifest identifies package `de.haefele.app.connect.mesh`, version `1.20.1` and version code `120001990`. Android's `apksigner` verified the package and reported signer certificate SHA-256 `472808b8debdb4d1066c4aa43b840b1a4f0724e7f3b3258a169b4cd90fd7ee15`. The certificate fingerprint has not been compared with a direct Play copy. The app's interface and setup code are bundled as Hermes bytecode version 84.

The upstream Mesh source is checked out in `ha-bluetooth-mesh/` at `688499a9b3080a9abb7b2a4cde3a6075ec83d921`. The Windows environment in `local/bench/windows-venv/` passed `pip check`. The built-in Qualcomm adapter saw one Mesh Provisioning beacon after the distributor was reset.

Windows completed PB-GATT provisioning and assigned unicast `0x0002`. The client connected to the single GATT Proxy advertising Node Identity and then received authenticated AppKey Status (Success, 30 ms) and Composition Data Page 0. The device reported one element, CID `0x07E9`, PID `0x1510`, VID `0x282F`, CRPL `200` and features `0x0003`.

- SIG models on element 0 are `0x0000`, `0x0002`, `0x1013`, `0x1200`, `0x1201` and `0x1202`.
- Häfele vendor models on element 0 are `0x1000`, `0x100B`, `0x1006` and `0x1002` under company ID `0x07E9`.

The first script stopped at model selection because Generic OnOff Server and Light Lightness Server were absent. A follow-up Windows session matched the proxy's Network ID and received successful Config Model App Bind statuses for the Health Server and Häfele models `0x1000` and `0x1002`. An AppKey-encrypted Health Attention Get received a reply. Generic OnOff Get timed out before the output was configured.

Windows configured port 1 for the white strip and read back `01 11 00`. The distributor rejoined with two elements. Windows bound the primary element's Generic OnOff Server and Light Lightness Server, then sent commands and read back settled levels of `16384`, `32768` and `65535` (25%, 50% and 100% of the Mesh Lightness range). It confirmed off, on again at the last nonzero level, and the final off state. The user visually confirmed every step of the slower replay.

After the user power-cycled the distributor, a new Windows session reconnected with the saved Mesh state. It read OnOff and Lightness at zero, set and read back 25% brightness, and returned the strip to off. This run reused the existing keys and model bindings. Mesh state and the run log are saved under `local/bench/`. The nRF52840 bring-up results are in [bring-up.md](bring-up.md).

## Windows bench wire record

This record separates the observed successful path from details that are required for an implementation. The Bluetooth Mesh Access bytes below are plaintext access payloads before Mesh network and upper-transport encryption. Do not copy ciphertext, key bytes, sequence numbers, or the commissioning credential from a log. The saved `local/bench/phase0_state.json` is secret state and must remain local.

### Transport and address state

| Stage | Required exchange | Bench observation |
|---|---|---|
| Initial provisioning | Connect to Mesh Provisioning service `0x1827`; subscribe to Data Out `0x2ADC`; send PB-GATT PDUs on Data In `0x2ADB`. Complete the standard PB-GATT link, capabilities, public-key/authentication, provisioning data and completion exchanges. | One element; FIPS P-256; no static or public-key OOB. The device advertised Blink and Push OOB; the client selected standard No OOB. The provisioner assigned unicast `0x0002`. |
| Proxy access | Find the provisioned node by its Mesh Proxy service `0x1828`; subscribe to Proxy Data Out `0x2ADE`; send Proxy PDUs to Data In `0x2ADD`. Match the proxy to the saved mesh using its Network ID, then establish the client-side filter as needed. | Node Identity was seen at the same BLE address on the initial join. Following reset, the same address exposed service `0x1827` despite no observed `0x1827` service data in advertising; the client connected directly to that GATT service to rejoin. |
| GATT framing | Each characteristic value is a Proxy Protocol PDU. The first octet contains SAR in the high two bits and message type in the low six bits. Write Data In without response and reassemble notifications from Data Out. Segment to `ATT_MTU - 3`; keep frames of one message in order and do not interleave messages. | The upstream bearer implements SAR TX segmentation and RX reassembly. Capture logs showed 66-byte maximum frame budget on the proxy connection. This is a client observation, not a required fixed MTU. |

PB-GATT and Proxy GATT message types are distinct from Mesh Access opcodes. Do not add a Proxy Protocol message-type octet to an Access payload by hand; the bearer frames the encrypted Mesh Network PDU. PB-GATT likewise carries provisioning PDUs, not Access messages.

### Provision, configure, reset, and rejoin

1. Provision over PB-GATT as described above, then connect to the proxy and add the AppKey. `Config AppKey Add` is one-octet opcode `00`, followed by the two 12-bit indexes packed into three octets, then the 16-byte AppKey. Its Device-Key-protected status is opcode `80 03`, with status and both indexes. The bench got Success. Key values are intentionally omitted.
2. Request Composition Data Page 0 with Device-Key-protected access bytes `80 08 00`. The status opcode is `02`; parse the page-zero header and element/model lists. Initial observation: one element at `0x0002`, CID `0x07E9`, PID `0x1510`, VID `0x282F`; it had SIG models `0x0000`, `0x0002`, `0x1013`, `0x1200`, `0x1201`, `0x1202` and vendor models `0x1000`, `0x100B`, `0x1006`, `0x1002` (company `0x07E9`). It had no SIG Generic OnOff Server or Light Lightness Server.
3. Send Device-Key-protected Config Model App Bind (`80 3D`) to the element address, AppKey Index, company ID, and model ID. Multi-octet numeric fields in Config parameters are little-endian. Bindings to the Health Server and vendor models `0x1000` and `0x1002` returned successful Model App Status (`80 3E`). An AppKey-encrypted Health Attention Get (`80 04`) also received Health Attention Status (`80 07`). These authenticated replies established the vendor/config path; they did not provide lighting control.
4. On vendor model `0x1002`, send Box Config Get with Access opcode bytes `C6 E9 07`. The company ID is little-endian. The reply used `C9 E9 07` with payload `00`, meaning zero configured entries.
5. Send Box Config Set on the same model with opcode bytes `C7 E9 07` and parameters `01 11 00`. Reading with Box Config Get returned `C9 E9 07` and `01 11 00`. On this firmware the fields mean count 1, white-strip type `0x11` (17), and zero-based output port 0 (port 1).
6. Generate a fresh 16-byte commissioning credential locally and send it with opcode bytes `C1 E9 07`. The response was `C3 E9 07` with status `01`. The bench then sent Device-Key-protected Config Node Reset, opcode `80 49`, and received Config Node Reset Status `80 4A`.
7. Reconnect at the known BLE address to the `0x1827` service and complete PB-GATT provisioning again. The device again offered Blink and Push OOB. The client selected No OOB. It now reported two elements, with primary unicast `0x0003` and secondary `0x0004`. Add the AppKey again and fetch Composition Data Page 0. Bind the AppKey to SIG Generic OnOff Server `0x1000` and SIG Light Lightness Server `0x1300` on primary element `0x0003`. Secondary `0x0004` also exposed an OnOff Server. For a SIG Model App Bind, include the two-byte Model ID and omit the company ID.

The credential write preceding Node Reset and the reason a second element appears after rejoin are observed sequence facts; the test did not isolate whether the credential is necessary or explain the firmware's composition change. Timing between credential set, reset, advertising change, and rejoin was not characterized. No fixed delay is established here; use protocol completion and discovery results rather than assuming a measured interval.

### Acknowledged lighting access payloads

Two-octet SIG opcodes are sent most-significant byte first. Multi-byte model parameters are little-endian. Use a fresh transaction identifier (TID) for each new transaction and wait for the matching status or perform a verifying Get. The tested forms had no optional transition fields.

| Operation | Access bytes before encryption | Expected status |
|---|---|---|
| Generic OnOff Get | `82 01` | `82 04` with present OnOff (and optional target/remaining-time fields) |
| Generic OnOff Set acknowledged, off/on | `82 02`, OnOff byte `00`/`01`, TID | `82 04` |
| Light Lightness Get | `82 4B` | `82 4E` with present lightness (and optional target/remaining-time fields) |
| Light Lightness Set acknowledged | `82 4C`, 16-bit Actual lightness little-endian, TID | `82 4E` |

The bench set acknowledged lightness values `0x4000` (25%), `0x8000` (50%), and `0xFFFF` (100%), then read after each transition settled. Set Status could show the prior present value and requested target during transition, so the immediate status was not treated as settled readback. The run also checked off, on at the last nonzero level, then off. The user visually confirmed each slow replay. After a later distributor power cycle, the saved state reconnected and the client read zero, set/read 25%, and restored off. Exact TID bytes, network sequence values, ciphertext, per-command latency, and transition duration are not part of this record; they are session-specific or were not measured as protocol constants.

For takeover, persist the mesh keys, IV Index, safe sequence reservation, node addresses, model bindings, and output map using the upstream state handling. Restart with that saved state, reconnect through the proxy, and verify state before sending writes. The bench reboot run reused existing keys and bindings; it did not reprovision.
