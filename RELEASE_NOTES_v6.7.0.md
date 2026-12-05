# ScaderESP32 v6.7.0 release notes

Released 2026-12-05. This release follows v6.6.0. It fixes Ethernet boards losing their network after a software reboot, changes when devices reboot themselves, and pins the Raft libraries to released versions.

## Summary

- **Ethernet recovers after a software reboot.** The Ethernet PHY is power-cycled at start-up.
- **No more scheduled 24-hour reboot.** A device now reboots only when it loses its network: when it is disconnected for 10 minutes, or when no packets arrive for 10 minutes.
- **Raft libraries are pinned** to release tags instead of `main`, so a build can be repeated exactly.

## Fixes

- **Ethernet dead after a software reboot (ESP32-POE-ISO, LAN8720).** On scadercellarout, the scheduled 24-hour reboot left the Ethernet PHY in a bad state: the link went up and down, no packets arrived and the board never got an IP address. The board then rebooted every 10 minutes for about 39 hours, until it was power-cycled by hand.
  - Cause: a software reset doesn't power-cycle the PHY. RaftCore only drove the PHY power pin (GPIO12) high.
  - Fix (RaftCore 1.72.0): the power pin is held low for 500 ms before the PHY is powered on. The time is the `ethPowerOffMs` network setting; 0 turns the power-cycle off.
  - Tested on scadercellarout: after the software reset at the end of an over-the-air update, it had an IP address within 5 s.

## Reboot behaviour

These settings are in `systypes/Common/SysTypes.json`, so they apply to every SysType:

| Setting | Before | Now | Meaning |
|---|---|---|---|
| `rebootAfterNHours` | 24 | 0 (off) | Scheduled reboot. It was added when the firmware was less stable. |
| `rebootIfDiscMins` | 10 | 10 | Reboot after 10 minutes without a network connection. |
| `rebootIfNoRxMins` | — | 10 (new) | Reboot after 10 minutes with no Ethernet packets received, even though the link looks connected. |

- `rebootIfNoRxMins` needs lwIP statistics (`CONFIG_LWIP_STATS=y`). They were already on for ScaderRelays and are now also on for ScaderShades. On a build without them the setting has no effect.
- Devices are monitored by nodeHomeServer, so a device that stays offline will still be noticed.

## Build and libraries

The Raft libraries are now pinned to release tags in `systypes/Common/features.cmake` (and, for RaftI2C, `systypes/ScaderOpener/features.cmake`). Each tag is the tip of that library's `main` at the time of this release.

| Library | Version | New since v6.6.0 |
|---|---|---|
| RaftCore | v1.72.0 | Ethernet PHY power-cycle (`ethPowerOffMs`); `rebootIfNoRxMins` |
| RaftSysMods | v1.34.0 | FileManager `SDFreqKHz` setting (not used by Scader) |
| RaftWebServer | v1.20.0 | — |
| RaftI2C | v1.27.0 | Version bump only (ScaderOpener only) |
| RaftMotorControl | v1.11.2 | — |

Copies in `raftdevlibs/` still override the pinned versions in a local build. To build exactly this release, build without `raftdevlibs/`, or check out each library at its tag. All four SysTypes were built from the pinned tags with no `raftdevlibs/` folder.

## Upgrading

- **Updating over the air** with the Raft CLI: `raft ota <IP> -s <SysType> -c`.
- **Until a device is updated**, it keeps rebooting every 24 hours. scadercellarout already runs this code; the other Ethernet boards are the most important to update.
- **Fleet status:**
  - **On this code:** scadercellarout (tested, built from `main` before the version tag).
  - **On v6.6.0:** lockfrontdoor and openerconservatory.
  - **Not yet updated:** the other ScaderRelays devices and shadeslanding. Update them one at a time and check MQTT and nodeHomeServer after each.

## Known issues

- **ScaderOpener's PIR sensors** false-trigger in bright sunlight. The planned fix is an mmWave radar sensor such as the HLK-LD2410.
