# ScaderESP32 v6.6.0 release notes

Released 2026-12-03. This release follows v6.5.5 and covers 18 commits.

The version jumps to 6.6.0 for two reasons:
- The fleet's previous firmware was an untagged 6.5.8 build, so the new version has to sort above it.
- This release moves to the latest Raft libraries and ESP-IDF 6.1.

## Summary

- **New build base:** latest Raft libraries on ESP-IDF 6.1, with more free flash on every SysType.
- **Fewer MQTT messages:** state-hash bugs that caused continuous or missed publishes are fixed. Traffic dropped from about 1,170 (lockfrontdoor) or 294 (openerconservatory) messages a minute to about 6.
- **Conservatory door opener (ScaderOpener):** ported to the new motor-control API, with more reliable opening and closing (details below).

## Build and libraries

- **ESP-IDF 6.1** is now the build target, set with `ESP_IDF_VERSION "6.1"` in `systypes/Common/features.cmake`.
- **Raft libraries** are built from `main`. This release was built and tested with these versions:

  | Library | Commit |
  |---|---|
  | RaftCore | cb0699c |
  | RaftSysMods | c877245 |
  | RaftWebServer | 6069e76 |
  | RaftI2C | 86788d6 |
  | RaftMotorControl | 94934c1 |

- **Device type records:** `systypes/Common/DeviceTypeSources.json` selects the device type records that are compiled in: AS5600, HX711 and BLEBTHome.
- **Runtime decoding is off:** `RAFT_RUNTIME_DECODE` and `RAFT_RUNTIME_DECODE_CODE` are both OFF, because every device type is compiled in. This saves about 19 KB.
- **RaftI2C is opt-in:** a SysType that needs it adds `RaftI2C@main` to its components and defines `SCADER_BUS_I2C`. Only ScaderOpener does this. Leaving it out saves about 90 KB on the other SysTypes.
- **Free flash** in the 0x1c0000 app partition: ScaderRelays 10%, ScaderShades 10%, ScaderMarbleRun 11%, ScaderOpener 7%. Before this release it was 4–6%.

## Fixes

- **Missed or continuous MQTT publishes.** Several modules cleared the shared state hash, which other modules also write to:
  - **DoorStrike:** with two doors, only the last door's state counted, so Front Door lock and open changes only appeared on the 10-second heartbeat.
  - **DoorOpener:** within its 330 ms rate-limit window, the hash alternated between empty and full, so openerconservatory published about 5 messages a second.
  - **ScaderLocks:** a bell press is now included in the hash, so it is published immediately.
- **BTHome, HX711 and the opener's motor sensors** now decode through RaftCore's padded decode helpers. A short BTHome advert is padded rather than decoding to nothing.
- **HX711 device type index.** It was hard-coded to 0, which is now the AS5600 index. As a result, force readings were treated as door angles: the angle flipped to 0 and the force was never read. The index is now looked up from the device type records.
- **HX711 read on ESP-IDF 6.1.** Every read failed with `ESP_ERR_NOT_SUPPORTED`, because on the ESP32-S3 a 25-bit full-duplex SPI transfer is no longer allowed. It now uses a half-duplex receive-only transfer, which still gives 25 clocks (channel A, gain 128).
- **ScaderRelays:** lwIP statistics are enabled (`CONFIG_LWIP_STATS=y`) so the Ethernet diagnostics can report packet counts.
- Unused MQTT topics are removed, and some return values are fixed.

## Conservatory door opener (ScaderOpener)

Tested on openerconservatory, at the door and over a night of normal use.

- **Motor commands** are ported to the RaftMotorControl motion API, with relative moves and no homing. This fixes the motor not moving on the new libraries.
- **Fast force cutoff.** The force is checked on every load-cell sample, about 44 a second, and the motor stops after 2 consecutive samples over the limit. The motor no longer re-engages or judders when someone holds the door.
- **New "Obstructed" state.** The door enters it when the force cutoff trips, or when a close stops short. The opener waits until the door has stopped moving, retries the close at most twice, then gives up. It no longer retries the close endlessly.
- **Two-stage close.** The door closes at normal speed and current until it is 10° short of closed. The last stretch then runs at 6°/s with the current raised from 0.25 A to 0.4 A, aimed 4° past closed, which pushes the door through the friction against the jamb.
  - The force cutoff for this stretch is 12 N. Pressing the door against the frame at the end of the close counts as Closed, not as an obstruction.
- **Backlash compensation.** The drive has about 6.6° of slack, which is lost on every move that reverses direction. That slack is now added to reversing moves; the amount is the `BacklashDegs` setting, default 6.5.
  - If a move still ends more than 3° short, the opener adds a top-up move, up to twice.
- **Faster:** the top speed is raised from 10 to 20°/s.
- **Optional settings** in the device's `ScaderOpener` settings block. Each has a code default:

  | Setting | Default |
  |---|---|
  | `CloseFinalDegs` | 10 |
  | `CloseFinalSpeedDegsPerSec` | 6 |
  | `CloseFinalCurrentAmps` | 0.4 |
  | `CloseOvershootDegs` | 4 |
  | `CloseFinalForceThresholdN` | 12 |
  | `BacklashDegs` | 6.5 |

- **Settings change on openerconservatory:** `ForceThresholdN` was lowered from 20 to 8. This is a saved setting on the device; the firmware doesn't change it.

## Upgrading

- **Old partition tables.** Devices first flashed with older firmware may have the old partition table, with 0x1b0000 app slots. Updating over the air never changes the partition table.
  - **ScaderOpener** images may not fit in the old slots. openerconservatory had to be flashed over USB.
  - **lockfrontdoor** still has the old table, but its image fits with 124 KB to spare.
  - To check a device, look for the partition table near the start of its serial boot log.
- **Updating over the air** with the Raft CLI: `raft ota <IP> -s <SysType> -c`. Use `-c` (upload with curl), because the default upload method failed on lockfrontdoor with "Connection reset by peer".
- **Fleet status:**
  - **On new firmware:** lockfrontdoor (tested OK) and openerconservatory (this release).
  - **Not yet updated:** the other ScaderRelays devices and shadeslanding. Update them one at a time and check MQTT and nodeHomeServer after each.

## Known issues

- **ScaderMarbleRun** still sends the old RaftMotorControl motion commands, so its motor won't move on these libraries. Don't update a MarbleRun device until it is ported.
- **ScaderOpener's PIR sensors** false-trigger in bright sunlight. This is a sensor limitation; the planned fix is an mmWave radar sensor such as the HLK-LD2410.
- **Raft library versions aren't pinned;** the build uses `@main`. To rebuild this release exactly, check out the library commits listed above.
