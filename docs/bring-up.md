# Bring-up results

Measurements from bringing the firmware up on 2026-12-08 and 2026-12-09, on one XIAO nRF52840 Sense, one distributor and one Zigbee2MQTT network. Times of day are local. The [README](../README.md) describes the design these numbers refer to.

On 2026-12-08 and 2026-12-09 the board ran the firmware, kept its Mesh settings across firmware updates, and controlled the distributor from serial commands and from Zigbee2MQTT. Since the fixes of 2026-12-09, serial and Zigbee2MQTT commands are fast and reliable.

- With the current image, 137 serial commands in a row were answered and none failed. They were sent 0.2, 0.5 and 1 second apart. The bridge needed 145 ms for a typical command, 100 ms of which is the wait before Bluetooth wakes, and 421 ms for the slowest.
- From Zigbee2MQTT, 27 commands in a row reached the light: on, off, brightness, brightness on an off light, and quick toggles. The bridge needed 135–642 ms each, typically 170 ms, and the user judged it as working well. Six of them lost one or two exchanges, most while toggling quickly. That is about four times the serial rate, so Zigbee traffic around a command still costs Bluetooth some replies.
- About 4% of Mesh exchanges go unanswered for serial commands, whatever the command pattern. Replies arrive at −73 to −92 dBm. A command now needs one exchange (two for `on`, and for `state` while the light is on), and a lost one costs 250 ms. The image before it needed three exchanges and lost 500 ms each time: 44 of its 350 commands lost at least one.
- Twice a bad spell followed a restart. At 09:42, about two minutes in, 5 of 40 quick commands failed with four to six exchanges lost in a row. At 18:35, between 30 and 105 seconds in, 10 of 40 failed while replies arrived at only −86 to −91 dBm. Some 600 commands between the two showed nothing like it, and neither did the dozen sent in the first minute after each restart from 19:00 on. The cause is unknown. The link is weak, so a shorter distance between bridge and distributor is the first thing to try.
- Scenes and groups over serial, on the evening of 2026-12-09: setting, listing, recalling and clearing scenes answered as documented, and a recalled scene took 137–183 ms, like a plain command. `groups` answered `Group 1`. Two scenes stored before a restart were listed again after it.
- From Zigbee2MQTT, at 19:28 that evening, all 18 Recall Scene commands for group 1 reached the bridge as group frames. Two named scene 1, which the bridge did not hold. Of the other 16, 8 failed and 6 lost two to seven exchanges: 87 of 95 Mesh exchanges went unanswered in those two minutes, and the user saw the light stay off at times. Five minutes later 20 recalls over serial lost 13 of 32 exchanges, 8 of them in one failed command, with no Zigbee frame in between. The link itself was bad that evening, at −78 to −86 dBm. Scene handling was not the cause. Since then a command gets three Bluetooth windows instead of one. With that image 30 serial recalls were all answered at the first attempt, so the extra windows have not been seen at work yet. At 19:53, 11 recalls from Zigbee2MQTT were then all answered at the first attempt, in 139–164 ms at −78 to −83 dBm, and the user saw every one take effect. Recalls from Zigbee are therefore not lossy in themselves, and what disturbed the link for those minutes at 19:28 is unknown.
- Until 2026-12-09 a lost exchange cost 15.75 seconds: `send_ttl` was `0xFF`, and Nordic's `model_ackd_timeout_get()` waited 3000 ms plus 50 ms times that value. Every answer of 16–49 seconds measured before was 1, 2 or 3 of these waits.
- Answer times measured before 2026-12-09 were up to a second too high, because the log left the board in batches. `CONFIG_LOG_PROCESS_TRIGGER_THRESHOLD=1` now sends each line at once.
- The bridge joined the Zigbee2MQTT network once the search covered all channels; the add-on defaults to channel 16 only. It rejoins by itself after each firmware update.
- The advertising bearer is sufficient. A GATT Proxy client was removed: its connection attempts failed repeatedly beside Zigbee, and removing it shrank the image by about 70 KB.
- One Zigbee network search took 2.7 seconds with Bluetooth suspended and 7.6–17 seconds with Bluetooth scanning all the time. The ZBOSS thread used about 98% of the CPU while searching beside always-on Bluetooth and 16–32% with Bluetooth on demand.
- Each run below sent serial commands. Where Bluetooth was on demand, it had to wake for each one.

| Zigbee state | Bluetooth | Slow or failed requests |
|---|---|---|
| Unjoined, searching, receiver always on | Always on | 1 of 7 |
| Unjoined, searching, receiver always on | On demand | 4 of 18 |
| Unjoined, search stopped | On demand | 4 of 20 |
| Joined, receiver always on | On demand | Not timed. The user reported Zigbee2MQTT commands delayed or lost; the log shows 1 timeout in 8 requests. |
| Joined, polling every 250 ms | On demand, 15.75 s reply wait | 10 of 20, seven of them failed |
| Joined, polling every 250 ms | On demand, 0.5 s reply wait, three exchanges a command | 44 of 350 at least 0.5 s late, none failed |
| Joined, polling every 250 ms | On demand, 0.25 s reply wait, one exchange a command | 5 of 137 about 0.25 s late, none failed |

Not yet determined: what caused the two bursts of failures after a restart, whether the request or the reply is lost in the 4%, and whether ZBOSS honours a poll interval below one second. Zephyr also rejects a beacon from the distributor as `Too short secure beacon (len 18)`, so the bridge does not follow IV Index updates.

## Not yet tested

- The three Bluetooth windows of an unanswered command have not been seen at work, because the link was clean after they went in. Unplugging the distributor would exercise them, and would show whether the bridge stays joined to Zigbee while every command fails.
- Transitions from Zigbee2MQTT. ZBOSS steps the level itself while the bridge publishes confirmed states into the same attributes.
- `join` answers, but restarting a timed-out network search with it is untested.
- A full scene table (16 scenes) and a failed scene save are handled in code but were not provoked.
