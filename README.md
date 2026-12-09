# Loox5 Zigbee bridge

Firmware that shows a Häfele Connect Mesh 6-way distributor (**850.00.042**) to a Zigbee network as a Dimmable Light. It runs on a Seeed XIAO nRF52840 Sense, which joins Zigbee as an end device and controls the distributor over Bluetooth Mesh. The Häfele app is not involved: a PC commissions the distributor once, and the bridge uses the keys of that network.

This is a working one-off, built and measured on one bridge, one distributor and one Zigbee2MQTT network on 2026-12-08 and 2026-12-09. It is not affiliated with Häfele.

## What works

- On, off, brightness and state reads, from Zigbee2MQTT and over USB serial.
- Zigbee groups and scenes, including a Recall Scene sent to a group.
- A command typically takes about 150 ms from the bridge accepting it to the distributor confirming it. Zigbee is told what the distributor confirmed, not what was requested.
- A command the distributor leaves unanswered is repeated for about 7.5 seconds before it counts as failed. The link has been clean since this went in, so it is untested in the field.
- The serial log shows every Zigbee frame the coordinator sends to the bridge, and the time, signal strength and lost exchanges of every command.

[Known limits](#known-limits) are at the end.

## How it works

The nRF52840 has one radio for both protocols, and Bluetooth has priority over Zigbee whenever it is awake. The bridge therefore keeps Bluetooth Mesh suspended and wakes it only while a command is in flight.

1. Zigbee is a polling end device. Its parent holds frames for it, and the bridge fetches them every 250 ms.
2. A command waits 100 ms so that Zigbee can answer its sender. Then Bluetooth wakes, sends one acknowledged Set over the advertising bearer and takes the distributor's reply as the confirmation.
3. Bluetooth is suspended again, and only then is the new state published to Zigbee.

[Runtime design](#runtime-design) has the details and the reasons.

## Hardware and tools

- Häfele Connect Mesh 6-way distributor 850.00.042 with a monochrome LED strip on port 1.
- Seeed XIAO nRF52840 Sense with its UF2 bootloader (S140 v7.3.0), powered over USB.
- A Zigbee network. Zigbee2MQTT was used.
- A Windows PC with Bluetooth, PowerShell, Python 3.12 or later and Docker, for commissioning, building and flashing.

## Getting started

1. **Commission the distributor** into a Mesh network of your own from the PC. [docs/research.md](docs/research.md) describes it. It has two stages: provisioning, then configuring the output and rejoining. On the bench they were done step by step in Python sessions. `tools/commission.py` puts them into one run, but it is untested: it was written afterwards and has never run against a distributor. The result is the saved Mesh state `local/bench/phase0_state.json`.
2. **Build** the firmware with that state: [Build](#build).
3. **Flash** the board: [Flashing](#flashing).
4. **Join Zigbee.** Permit joining on the coordinator. An unjoined bridge searches all channels for 200 seconds after power-up, and the serial command `join` restarts the search. The bridge appears as `Loox5 Mesh Bridge`, a Dimmable Light at endpoint 10.
5. **Control it** from Zigbee, or over USB serial with `.\loox.ps1`: [Serial commands](#serial-commands).

## Repository layout

| Path | Contents |
|---|---|
| `firmware/src/main.c` | Bridge loop: command queue, Bluetooth windows, retries, confirmed state |
| `firmware/src/mesh.c` | Bluetooth Mesh client for Generic OnOff and Light Lightness |
| `firmware/src/zigbee.c` | Zigbee Dimmable Light endpoint and the log of received frames |
| `firmware/src/scenes.c` | Scene table shared by Zigbee and the serial commands |
| `firmware/src/admin.c` | Serial scene and group requests, run on the Zigbee thread |
| `firmware/src/console.c` | Serial commands |
| `firmware/src/fatal.c` | Crash policy |
| `firmware/build.ps1`, `firmware/flash.ps1` | Build in Docker, and checked flashing over UF2 |
| `loox.ps1` | Sends one serial command to the bridge |
| `tools/commission.py` | Commissions a distributor in one run. Untested on hardware |
| `tools/check_commission.py` | Checks that script against a simulated distributor, without a radio |
| `docs/research.md` | Commissioning without the app: plan, bench results and wire record |
| `docs/bring-up.md` | Measurements, and what is not yet tested |
| `Dockerfile.jadx` | Pinned JADX image for inspecting the vendor app |

## Private data

`local/` and `ha-bluetooth-mesh/` are created during setup and are ignored by git. `local/` holds the Mesh keys in three forms: the saved bench state, the generated header and DeviceKey file under `local/firmware/private/`, and every built UF2 image. Keep all of them private. Whoever has the keys can control the distributor from within radio range.

## Build

The build runs in Nordic's `sdk-nrf-toolchain` v3.4.2 container with the Zigbee R23 add-on v1.4.1, for the board target `xiao_ble/nrf52840/sense`. From the repository root, the first build also fetches the pinned Nordic sources.

```powershell
.\firmware\build.ps1 -UpdateSdk
```

Run `.\firmware\build.ps1` for subsequent builds. The expected output is `local/firmware/loox5-xiao-sense.uf2`. The SDK checkout and intermediate compilation files use the Docker volume `loox5-ncs-3.4.2`. Add `-Pristine` after adding a devicetree overlay or configuration file, because an existing build directory does not pick up new files. Add `-Diag` for a bring-up image whose serial command `threads` prints stack and CPU use per thread.

The build reads the saved Mesh state (`-StateFile`, by default `local/bench/phase0_state.json`). It imports the NetKey, AppKey, key indexes and IV Index, and the address of the distributor's lighting element, which was `0x0003` on the bench. Pass `-MeshTarget` when the state holds several nodes. The bridge gets its own unicast address (`-MeshSource`, by default `0x7FFE`) and a separate, generated DeviceKey. Allow the board to retain its Mesh settings through firmware updates so its transmit sequence stays valid.

[Nordic toolchain images](https://github.com/nrfconnect/sdk-nrf/pkgs/container/sdk-nrf-toolchain) · [Zigbee add-on releases](https://github.com/nrfconnect/ncs-zigbee/releases)

## Flash layout

The UF2 bootloader fixes both ends of the application area. The application starts at `0x27000`, and the bootloader accepts image blocks only below `0xEA000`. `firmware/boards/xiao_ble_nrf52840_sense.overlay` places Zigbee's storage between the application and the Mesh settings, and disables the unused IMU.

| Range | Contents |
|---|---|
| `0x00000`–`0x27000` | MBR and S140 v7.3.0, left as the bootloader expects them |
| `0x27000`–`0xE3000` | Application: 752 KB available, about 508 KB used |
| `0xE3000`–`0xEB000` | ZBOSS NVRAM (Zigbee network state) |
| `0xEB000`–`0xEC000` | ZBOSS product configuration |
| `0xEC000`–`0xF4000` | Zephyr settings (Mesh keys, sequence number, replay list) |
| `0xF4000` upward | UF2 bootloader |

## Flashing

```powershell
.\firmware\flash.ps1
```

The script checks every UF2 block (family `0xADA52840`, start `0x27000`, end at most `0xEA000`), asks the running bridge over serial to restart into its bootloader, confirms that the drive's `INFO_UF2.TXT` names this board and S140 v7, and copies the image. Windows once dropped the copy on a freshly mounted drive and left the board in its bootloader, so the script repeats a failed copy while the drive is still there. `-CheckOnly` stops after the image check. If the bridge does not answer, double-tap the reset button so the bootloader drive appears, then run the script again. Flashing leaves the Mesh settings and the Zigbee network state in place.

The board's original contents were saved as `local/firmware/xiao-before-loox5.uf2` before the first flash. `flash.ps1` does not accept that file, because it uses a different UF2 family.

## Serial commands

The bridge is a USB serial port (VID `2FE3`, PID `0004`, 115200 baud). It prints its log there and reads one command per line, ended by a carriage return. `.\loox.ps1 <command>` sends one line and prints the log until the bridge has answered and stayed quiet for 300 ms. A command may have several words: `.\loox.ps1 scene recall 1 2`. Pass `-Port` when more than one USB serial port is attached.

| Command | Effect | Answer |
|---|---|---|
| `1`–`100` | Light Lightness Set to that percentage, switching on | `Light on at 25%, -78 dBm, 160 ms, 0 lost` |
| `0` or `off` | Generic OnOff Set off | `Light off, -78 dBm, 160 ms, 0 lost` |
| `on` | Generic OnOff Set on, then a read of the level the distributor restored | As for a percentage |
| `state` | Reads on/off, and the level when the light is on | As above |
| `scenes` or `scene list` | Lists the scenes stored on the bridge | `Scene 1/2: off`, one line a scene |
| `scene set <group> <id> <level>` | Stores a scene; the level is `1`–`100`, or `0` or `off` | `Scene 1/0: 100%` |
| `scene clear <group> <id>` | Removes a scene | `Scene 1/0 cleared` |
| `scene recall <group> <id>` | Recalls a scene the way Zigbee does | As for a percentage |
| `scene recall <id>` | The same, when one stored scene has that id | As for a percentage |
| `groups` or `groups list` | Lists the Zigbee groups the bridge belongs to | `Group 1`, one line a group |
| `join` | Restarts the Zigbee network search after it has timed out | `Zigbee join requested` |
| `bootloader` | Restarts into the UF2 bootloader | The bootloader drive appears |
| `threads` | `-Diag` images only: stack and CPU use per thread | Thread table |

Other input answers `Use 0-100, on, off, state, scene or groups`. A failed Mesh request answers `Mesh operation <n> failed: <error> after <ms> ms`. Serial and Zigbee commands enter the same queue on the same level scale (ZCL `0`–`254`), so a command from Zigbee2MQTT prints the same answer line.

An answer reports what the distributor confirmed, not the request. Its reply to a Set names the state it is heading for, so no read follows a Set. The three numbers are the signal strength of its last reply, the time from the bridge accepting the command to that reply, and how many exchanges the distributor left unanswered on the way. The percentage is the level Zigbee is told.

A scene is named `group/id`. Group 0 holds scenes stored on the device itself, outside any group. The serial commands read and write the table that Zigbee uses, so `scenes` also shows what Zigbee2MQTT stored, and a recall from Zigbee2MQTT uses a scene set over serial. A group recall reaches the bridge only while it is a member of that group, so setting a scene for another group also answers `Bridge is not in group <n>`. Membership is managed from Zigbee2MQTT.

## Received Zigbee messages

The bridge logs every Zigbee (ZCL) frame that reaches its endpoint, before the stack acts on it:

```
loox_zigbee: Group from 0x0000: cluster 0x0005 command 0x05 seq 116 [010000ffff]
loox_zigbee: Direct from 0x0000: cluster 0x0006 general 0x00 seq 113 [0000]
```

The fields are how the frame was addressed (`Direct`, `Group` or `Broadcast`), the sender's short address (`0x0000` is the coordinator), the cluster, the command with its ZCL sequence number, and the payload after the ZCL header in hex. `command` marks a command of that cluster, and `general` a ZCL-wide one such as Read Attributes (`0x00`) or Default Response (`0x0b`). Both examples were captured. The first is a Recall Scene from Zigbee2MQTT: group `0x0001`, scene `0x00` and transition time `0xffff` (none), with multi-byte fields little-endian. The second arrived two seconds after a rejoin: Zigbee2MQTT reads attribute `0x0000` (OnOff) of the On/Off cluster. These lines come from the log module `loox_zigbee`, so `.\loox.ps1` does not take them for an answer.

| Cluster | Commands |
|---|---|
| `0x0003` Identify | `0x00` identify |
| `0x0004` Groups | `0x00` add, `0x01` view, `0x02` get membership, `0x03` remove, `0x04` remove all |
| `0x0005` Scenes | `0x00` add, `0x01` view, `0x02` remove, `0x03` remove all, `0x04` store, `0x05` recall, `0x06` get membership |
| `0x0006` On/Off | `0x00` off, `0x01` on, `0x02` toggle |
| `0x0008` Level Control | `0x00` move to level, `0x01` move, `0x02` step, `0x03` stop; `0x04`–`0x07` are the same with on/off |

## Runtime design

This describes the firmware as of 2026-12-09. It differs from the plan in [docs/research.md](docs/research.md) in one point: Zigbee polls instead of listening all the time. The two radios take turns, and Bluetooth holds the radio only while a command is in flight.

- **Zigbee** is a polling (sleepy) end device. Its receiver is off between polls of its parent, requested every 250 ms, and the parent holds frames until the next poll. An unjoined bridge searches all channels for 200 seconds after power-up, and `join` restarts the search. The stack uses the R22 joining flow, which is the add-on's default.
- **Bluetooth Mesh** uses the advertising bearer only, at +8 dBm, and is suspended between requests. Bluetooth has priority over Zigbee in Nordic's controller whenever it is awake, so the bridge keeps it awake as briefly as it can.
- **One command** runs in this order. The bridge accepts it, waits 100 ms so Zigbee can answer its sender, wakes Bluetooth, sends the Set, and takes the distributor's reply as the confirmation. It then suspends Bluetooth and only after that publishes the new state to Zigbee. Commands that queue up meanwhile share the same Bluetooth window. A state refresh runs after 30 seconds without a command.
- **Retries.** The distributor answers in about 50 ms. The bridge waits 250 ms for a reply (`CONFIG_BT_MESH_MOD_ACKD_TIMEOUT_BASE`, with the per-hop part set to 0) and repeats an unanswered message for up to 2 seconds (`PATIENCE_MS` in `firmware/src/mesh.c`). Sets are absolute, so a repeat is harmless. A command that is still unanswered ends the Bluetooth window. The bridge then rests Bluetooth for two poll intervals (500 ms), so that Zigbee reaches its parent, and runs the command again: up to three windows (`COMMAND_WINDOWS` in `firmware/src/main.c`), about 7.5 seconds in all. A newer command that arrives meanwhile replaces it. After the last window Zigbee is told the last confirmed state again. Each window's 2 seconds stay below the 3 seconds (12 polls) after which ZBOSS gives up on its parent. The answer line counts the time and the lost exchanges of all windows.
- **Threads.** ZBOSS busy-waits whenever it has pending work, because its idle hook is empty in this add-on, so its thread has the lowest application priority. At the add-on's default priority it starved the bridge loop, logging and the console. As a polling device it uses about 1% of the CPU. The console has the highest priority so that `bootloader` always works, and the bridge starts 3 seconds after power-up. The bridge loop has its own 8 KB stack: CryptoCell key generation during Mesh initialization overflowed the main stack and reset the board before USB came up.
- **Scenes and groups.** Nordic's scene library keeps up to 16 scenes on the bridge. `firmware/src/scenes.c` compiles the library's source into itself, because the scene table is private to that file and the serial commands need it. `CONFIG_ZIGBEE_SCENES` therefore stays off, and the table size is set in `scenes.c`. The library's default of 3 refuses further scenes without a log line, and changing the size discards the stored scenes. Serial scene and group requests run on the ZBOSS thread (`firmware/src/admin.c`). ZBOSS offers no list of groups, so `groups` tests every group address. Storing a scene from Zigbee captures the on/off state and level last published to Zigbee. A recall queues on/off and then a level; the bridge folds the two into one Mesh message, so the light does not show its old level first. A recalled "off" scene only switches off. Group commands from Zigbee2MQTT reach the bridge although it polls.
- **Scene persistence.** Until 2026-12-09 no scene survived a restart. Nordic's library registers its settings handler in `zcl_scenes_init()`, and the bridge called that before the settings subsystem started. `settings_subsys_init()` then emptied the handler list, so the table was saved on every change and never read back, without any log line. `scenes.c` now declares a static handler for the same key, which loads whatever the start order. A failed save answers `Scene table not saved: <error>`.
- **Storage.** Mesh state and the scene table are Zephyr settings kept in NVS. `prj.conf` enables NVS itself, because the Zigbee add-on switches it on only together with its own scene library or FOTA, and settings without a backend are not stored at all. `firmware/src/mesh.c` refuses to build without the NVS backend: the distributor ignores a bridge that has forgotten its sequence number.
- **Crashes** are logged, USB stays up for 10 seconds, and then the board restarts.

## Known limits

- One monochrome output: port 1 of one distributor, as one Zigbee endpoint.
- The Mesh keys are compiled into the image, so every installation builds its own. No binaries are published.
- The bridge does not follow Mesh IV Index updates: Zephyr rejects the distributor's beacon as `Too short secure beacon (len 18)`.
- The bridge reads the distributor's state after 30 seconds without a command, so a change made by other means should reach Zigbee within that time. This path was not tested.
- The test link was weak, with replies at −73 to −92 dBm, and had bad minutes. [docs/bring-up.md](docs/bring-up.md) has the measurements and the list of what is not yet tested.
- The tooling is PowerShell on Windows.

## License

MIT, see [LICENSE](LICENSE). The build fetches Nordic's nRF Connect SDK and Zigbee add-on, which keep their own licenses. None of their source is stored here.
