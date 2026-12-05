# Plan: move ScaderESP32 to the latest Raft libraries

Status: in progress, 2026-12-02. Steps 1, 2, 3.1 and 3.2 are done in this repo and build-verified against Raft `main` for all four SysTypes. Nothing has been flashed.

## Summary

- ScaderESP32 `main` (60554ac) builds only against the Raft library versions from August 2026. They are vendored in `raftdevlibs/` on the `deploy/scader-2026-12-01` branches.
- Against current Raft `main` (RaftCore cb0699c, RaftSysMods c877245, RaftI2C 86788d6, RaftWebServer 6069e76), every SysType fails. Each fails with the same 11 errors: `poll_HX711`, `poll_AS5600` and `poll_BLEBTHome` are not declared.
- **There is one root cause.** RaftCore now keeps one file per device type record, and `systypes/Common/features.cmake` points at a path that the new build script no longer resolves. So **no device type records are compiled in at all**.
- Adding a `DeviceTypeSources.json` that selects the three records we use fixes it. **All four SysTypes then build with 0 errors.**
- The decode function signature is unchanged, so no C++ changes are required to build.
- What still needs deciding and doing:
  1. Adopt the new padded decode helpers, particularly for BTHome (step 2).
  2. Get the firmware size back under control. The images grow by about 170 KB, leaving 4–6% free. Done: switching off RaftCore's runtime decoding recovers about 19 KB, and leaving RaftI2C out where there is no I2C bus about 70 KB more. The Ethernet SysTypes now have 10–11% free (step 3).
  3. Check the behaviour changes that come with the newer libraries (step 4).
  4. Pin the library versions (step 5).
  5. Roll out to the fleet carefully (steps 6–7).

## What changed in Raft (relevant to Scader)

| Area | Change | Effect on ScaderESP32 |
|---|---|---|
| Device type records | `devtypes/DeviceTypeRecords.json` replaced by `devtypes/records/<Key>.json`, plus named sets (`sets/common.json`, `sets/extended.json`). A project selects records with `systypes/{Common,<SysType>}/DeviceTypeSources.json` (`devdocs/device-type-record-management-plan.md` §3.3) | **Breaks the build** (see root cause) |
| Decoding | `DeviceTypeRecords::decodePollData()` / `decodeNewestPollRecord()` pad a short last record with zeros before decoding. Calling `pollResultDecodeFn` directly still works, but a short record "decodes to nothing" (RaftCore fc7afa2) | Affects `ScaderBTHome`, whose adverts vary in length |
| Runtime decoders | `RAFT_RUNTIME_DECODE` (default ON) builds decoders from attribute lists, for type files loaded at runtime; `RAFT_RUNTIME_DECODE_CODE` (default OFF) interprets custom decode/init code | Not needed. Switch off; saves about 19 KB (step 3.1) |
| MQTT client | Rewritten. QoS 1 publishes are tracked until acknowledged (PUBACK); a PUBACK or PINGRESP timeout closes the connection; a partial send closes the connection rather than corrupting the stream; `readyToSend` applies back-pressure (`MAX_PUB_IN_FLIGHT`) | Fixes the corrupted-frame bug seen on lockfrontdoor. Our topics use `qos: 1`, so acknowledgement tracking applies (step 4) |
| Networking | Ethernet diagnostics (`EthDiag`, PR #62, merged 2026-12-01). New WiFi options, all additive: `wifiSTAConnectBySignal` (default **true**), fast reconnect (default false), static IP, `wifiBand`, `wifiTxPowerDbm` | Diagnostics carried forward. One WiFi default differs (step 4) |
| Build | Build variants (`RAFT_BUILD_VARIANT`, default `dev`; `sdkconfig.<variant>.defaults`); ESP-IDF 6.1 compile fixes (uart_config_t, BTHome `PLACE_IN_SECTION`) already upstream | The `deploy/...` branch fixes are no longer needed |
| Config keys | No keys removed from MQTTManager, StatePublisher, LogManager/LoggerLoki, NetworkSettings or NetworkManager; additions only | Existing SysTypes JSON and device-saved config remain valid |

## Root cause

`systypes/Common/features.cmake` contains:

```cmake
set(DEV_TYPE_JSON_FILES "devtypes/DeviceTypeRecords.json")
```

In RaftCore `scripts/RaftBootstrapPhase2.cmake` (device type selection, around line 386):
- Only a path starting with `/devtypes/` is searched for in RaftCore. Only that form maps the old single file name onto the new `devtypes/records/` folder.
- Our path has no leading slash, so the script looks for `<raftcore>/devtypes/DeviceTypeRecords.json`, which no longer exists.
- It then prints `WARNING: File not found: devtypes/DeviceTypeRecords.json` and carries on with an empty list (`DEV_TYPE_JSON_FILES: ` in the build log).
- The generated `DevicePollRecords_generated.h` therefore has no `poll_*` structs.

Code that uses the generated structs:

| File | Records |
|---|---|
| `components/hardware/MotorMechanism/MotorMechanism.cpp:47-92` | AS5600, HX711 (`registerForDeviceData` callbacks) |
| `components/hardware/HX711/DeviceHX711.h:126,222` | HX711 |
| `components/Scader/ScaderBTHome/ScaderBTHome.cpp:64,159` | BLEBTHome |
| `components/hardware/MMWave/DeviceMMWave.h:99` | Whatever type is configured; not used by any current SysType |

These are compiled into every SysType, so every SysType needs all three records.

## Steps

### 1. Select device type records explicitly (required)

Add `systypes/Common/DeviceTypeSources.json`:

```json
{
    "sources": {
        "raftcore": { "bundled": true }
    },
    "builtin": {
        "include": ["raftcore:AS5600", "raftcore:HX711", "raftcore:BLEBTHome"]
    }
}
```

Delete the `DEV_TYPE_JSON_FILES` line from `systypes/Common/features.cmake`.
- With a `DeviceTypeSources.json` present, a `/devtypes/...` entry is a fatal error.
- A relative entry only produces the "File not found" warning.

**Verified:** in a scratch copy (ScaderESP32 60554ac + Raft `main` as above), ScaderOpener, ScaderRelays, ScaderShades and ScaderMarbleRun all build with 0 errors. The generated header has `poll_AS5600`, `poll_HX711` and `poll_BLEBTHome`.

**Why explicit records rather than `raftcore:*`:**
- The August build compiled in every RaftCore record (34). There are now 80.
- Only ScaderOpener has an I2C bus (`I2CA`, pins 41/42, for its AS5600), so no other SysType auto-detects anything.
- Listing records keeps flash down and makes the dependency visible.
- If a board gains an I2C sensor, add its record in that SysType's own `DeviceTypeSources.json`, not in Common.

### 2. Use the padded decode helpers (done)

Done: BTHome and DeviceHX711 call the static `DeviceTypeRecords::decodePollData(decodeFn, pollDataSizeBytes, ...)` (they now keep `_pollDataSizeBytes` alongside `_pDecodeFn`), and MotorMechanism calls `deviceTypeRecords.decodePollData(deviceTypeIdx, ...)`. All keep `maxRecCount` 1, so they decode the same (first) record as before, and nothing is allocated on the bus task unless a record is short. MotorMechanism now skips an update when nothing decodes (the poll structs have no initialisers, so it used to act on uninitialised values), and DeviceHX711 zero-initialises its struct. DeviceMMWave keeps a decode function but never calls it, so it is unchanged. Image growth: under 400 bytes.

Original plan:


Replace direct `_pDecodeFn(...)` / `pDecodeFn(...)` calls with the RaftCore helpers. Pass the record's `pollDataSizeBytes` with the static overloads where a cached decode function is kept.

| Call site | Change |
|---|---|
| `ScaderBTHome.cpp:159-163` | `deviceTypeRecords.decodeNewestPollRecord(...)`, or `decodePollData(...)` with `maxRecCount` 1. **This one matters:** BTHome adverts vary in length, and an unpadded short advert decodes to nothing, which shows up as silently missing sensor readings |
| `MotorMechanism.cpp:51-61, 86-92` | `decodeNewestPollRecord`. The registerForDeviceData callbacks run on the bus task, so pass a scratch buffer as the header advises |
| `DeviceHX711.h:222-225` | `decodePollData` with the static overload (it keeps `_pDecodeFn`) |
| `DeviceMMWave.h` | Same pattern; not built into any current SysType, so compile-check only |

HX711 and AS5600 polls are fixed-length, so these are consistency and robustness changes rather than fixes. Keep them in a separate commit from step 1, so the build fix can be tested on its own.

### 3. Flash budget (decide before rollout)

App image sizes (partition 0x1c0000 = 1,835,008 bytes). All builds verified with 0 errors:

| SysType | Aug libs (deploy branch) | Raft `main` + step 1 | + step 3.1 (runtime decoding off) | + step 3.2 (no RaftI2C) | Free now |
|---|---|---|---|---|---|
| ScaderRelays | 0x183a40 (1,587,776) | 0x1ad900 (1,759,488) | 0x1a8ce0 (1,740,000) | 0x1922a0 (1,647,264) | 10% (183 KB) |
| ScaderShades | 0x1827f0 (1,583,088) | 0x1ac670 (1,754,736) | 0x1a7ac0 (1,735,360) | 0x191070 (1,642,608) | 10% (188 KB) |
| ScaderOpener | 0x17a1a0 (1,548,704) | 0x1a3f70 (1,720,176) | 0x19f440 (1,700,928) | 0x19f430 (1,700,912), keeps RaftI2C | 7% (131 KB) |
| ScaderMarbleRun | – | 0x1a9f30 (1,744,688) | 0x1a5390 (1,725,328) | 0x18e970 (1,632,624) | 11% (198 KB) |

The last column is a clean build of this repo (`raft build -s <SysType> --docker -c`) with `raftdevlibs` at RaftCore cb0699c, RaftSysMods c877245, RaftI2C 86788d6, RaftWebServer 6069e76.

Where the growth comes from (ScaderRelays linker maps, Aug libs vs Raft `main` with step 3.1). The Raft libraries add +136 KB in total:

| Object | Change | Needed by Scader? |
|---|---|---|
| RaftCore DeviceManager | +32 KB (20 → 52 KB) | Partly. Scader uses DevMan for HX711, AS5600 and BTHome; much of the growth is type-file, named-value and REST support |
| RaftCore DeviceTypeFileLoader | +14 KB (new) | No: runtime type files |
| RaftCore DeviceTypeGrammar | +7.5 KB (new) | No: checks type files at runtime |
| RaftI2C DeviceIdentMgr, BusStatusMgr, BusScanner, BusI2C, DevicePollingMgr | +29 KB | Only ScaderOpener has an I2C bus |
| RaftCore WiFiDiagnostics | +6 KB (new) | Not on the Ethernet devices |
| RaftCore NetworkSystem | +5.7 KB | Yes (includes the Ethernet diagnostics) |
| RaftCore DeviceTypeRecords | +4.6 KB | Yes |
| RaftCore DeviceActionEncoder | +3.7 KB (new) | Probably not |
| Others (NetworkManager, FileManager, REST, file streaming, OTA, …) | +2–3 KB each | Mostly yes |

Options, in order of effort:

1. **Switch off runtime decoding. Done.** About 19 KB per image. In `systypes/Common/features.cmake`:
   ```cmake
   # Scader compiles its device types in and loads no type files at runtime
   set(RAFT_RUNTIME_DECODE OFF)
   set(RAFT_RUNTIME_DECODE_CODE OFF)
   ```
   - `RAFT_RUNTIME_DECODE` builds decoders from a record's attribute list at runtime. The generated decoders compiled in for AS5600, HX711 and BLEBTHome are unaffected.
   - `RAFT_RUNTIME_DECODE_CODE` (the interpreter for custom decode/init code in type files) is already OFF by default. Setting it explicitly documents the intent and protects against a future default change.
   - These are the only two existing RaftCore switches for device-type features. Of the others, `RAFT_CORE_NO_DEVICE_MANAGER` would remove DevMan, which Scader needs, and `RAFT_NO_NETWORKING` isn't applicable.
2. **Leave RaftI2C out of the SysTypes without an I2C bus. Done.** About 90 KB per image for Relays, Shades and MarbleRun.
   - `RaftI2C@main` is no longer in Common's `RAFT_COMPONENTS`. `systypes/ScaderOpener/features.cmake` appends it and sets `SCADER_BUS_I2C`.
   - `main/main.cpp` includes `BusI2C.h` and registers the I2C bus only `#ifdef SCADER_BUS_I2C`.
   - `components/hardware` no longer REQUIRES RaftI2C, and `MotorMechanism.h` no longer includes `BusI2C.h` (neither used anything from it). RaftMotorControl doesn't depend on RaftI2C, so MarbleRun is unaffected.
   - A SysType that gains an I2C bus adds the same two lines as ScaderOpener (documented in Common's features.cmake). Without them, an `I2C` bus in its SysTypes.json is not created.
3. **New RaftCore switch for runtime type files** (upstream work). A `RAFT_TYPE_FILES OFF`-style switch would remove DeviceTypeFileLoader, DeviceTypeGrammar, and the type-file parts of DeviceManager and its REST API. Likely 25–35 KB, to be confirmed by building it. It belongs in RaftCore next to `RAFT_RUNTIME_DECODE`, since any memory-constrained product that compiles its types in would benefit.
4. **Smaller candidates:** WiFiDiagnostics (6 KB) for Ethernet-only builds, and DeviceActionEncoder (3.7 KB). Each needs a RaftCore switch too, so they are only worth doing alongside option 3.
5. **lockfrontdoor has the old partition table.** It is on 6.0.2, whose app slot is 0x1b0000 = 1,769,472 bytes, and OTA never rewrites the partition table. With 3.1 and 3.2, the new ScaderShades image fits with 124 KB to spare. Plan one USB/serial flash to the current partition table, which also moves the FS partition so LittleFS is reformatted; NVS config survives. Do it while someone is at the door.
6. **Don't let the remaining margin disappear:** add a size check to the build (fail if free space < 5%).

### 4. Behaviour changes to check (no code change expected)

- **MQTT QoS 1 tracking.** `scaderIn` and `scaderOut` use `qos: 1`.
  - The client now waits for PUBACKs.
  - A missing PUBACK for 10 s, or a missing PINGRESP, closes the connection, and publishing pauses at `MAX_PUB_IN_FLIGHT`.
  - Mosquitto acknowledges promptly, so expect no change. But compare reconnect counts (`getStatusJSON`) before and after on one device.
  - Consider whether `scaderOut` needs QoS 1 at all. Status is re-sent every 10 s, so QoS 0 is simpler.
- **`wifiSTAConnectBySignal` defaults to true.** WiFi devices pick the strongest access point for the SSID. Probably an improvement on a mesh network. Watch for devices hopping between access points.
- **Unified publishing.** No change; it is already in ScaderESP32 6.5.x.
- **Ethernet diagnostics.** Now in RaftCore `main`. Keep `CONFIG_LWIP_STATS=y` in `systypes/ScaderRelays/sdkconfig.defaults`.

### 5. Pin library versions (done in v6.7.0)

Done 2026-12-05 in ScaderESP32 v6.7.0: RaftCore@v1.72.0, RaftSysMods@v1.34.0, RaftWebServer@v1.20.0, RaftI2C@v1.27.0 and RaftMotorControl@v1.11.2.

Originally deferred 2026-12-02: the libraries stay at `@main` for now. Pinning needs new releases first, because RaftCore v1.69.0 predates the Ethernet diagnostics and RaftI2C v1.26.0 predates identSlots. RaftCore is pinned by a release tag, not a commit, since the build bootstraps from that release's assets. So pinning means tagging RaftCore v1.70.0 and RaftI2C v1.27.0, then pinning those plus RaftSysMods v1.33.0, RaftWebServer v1.20.0 and RaftMotorControl.


- `systypes/Common/features.cmake` lists `RaftCore@main` and the other libraries at `@main`. In addition, a `raftdevlibs/` copy silently takes precedence (CMakeLists.txt line 27).
- So the same ScaderESP32 commit can build very different firmware depending on the machine and the date. That is how `main` came to build only against stale local copies.
- After migrating, pin tags or commits (e.g. `RaftCore@v1.x.y`) and record them in the commit message.
- Treat `raftdevlibs/` as development-only. It is worth a build-log line saying "using local raftdevlibs/RaftCore at <sha>".

### 6. Build and test

1. Build all four SysTypes with `-c` (clean), and check there are no new warnings in `components/` or `main/`.
2. Bench test where hardware is available, otherwise on the least critical fleet device of each type:

   | SysType / feature | Device | Check |
   |---|---|---|
   | ScaderRelays | scadergames | Relays switch from the home server; `scader/out` every 10 s; version string |
   | ScaderRelays + Ethernet | scadercellarout | `EthDiag` lines on the serial logger (Grafana `{job="scader-serial"}`) |
   | ScaderRelays + BTHome | scaderlinen or scaderoffsrv | BTHome sensor readings present and changing (they go missing if decoding fails) |
   | ScaderRelays + ElecMeters | scaderelecmeter | Four CT readings; HA `sensor.elec_*_panel` keep updating |
   | ScaderOpener (AS5600 + HX711) | openerconservatory | `doorCurAngle` matches the door; force reading sane; a full open/close cycle |
   | ScaderShades | shadeslanding | Shades move; light-level readings |
   | ScaderShades + Locks | lockfrontdoor | Last (step 7) |

3. Compare 24 h of MQTT rates per device before and after. The expected rate is about 0.1 msg/s plus changes; the publish-rate bugs fixed in 6.5.5-6 must stay fixed.

### 7. Rollout

Current fleet (from `scader/out`, 2026-12-02):

| Device | Firmware | SysType / modules |
|---|---|---|
| scadercellarout | 6.5.5-6-g60554ac | ScaderRelays |
| scadercellarin, scadergames, scadergardenroom, scaderoffcoffee, scaderoffdsk, scadersmallbed, scaderutility | 6.5.5 | ScaderRelays |
| scaderlinen, scaderoffsrv | 6.5.5-dirty | ScaderRelays + BTHome |
| scaderelecmeter | 6.5.5-dirty | ScaderRelays (ElecMeters) |
| openerconservatory | 6.5.8 | ScaderOpener |
| shadeslanding | 5.12.1 | ScaderShades |
| lockfrontdoor | 6.0.2-2-g1b0ba17 | ScaderShades (Locks); old partition table |
| rfidfrontdoor | 5.10.1 | ScaderRFID: no SysType in this repo; out of scope |

Order, all over the network (`raft ota <host> -s <SysType>`):
1. scadergames
2. scadercellarout
3. the rest of the Relays devices
4. scaderlinen / scaderoffsrv (BTHome)
5. scaderelecmeter
6. openerconservatory
7. shadeslanding
8. lockfrontdoor, with someone at the door, or by USB per step 3.3

Between stages, wait at least a few hours and check that the alerts and Grafana are quiet.

**Rollback:**
- Keep the previous `.bin` for each SysType.
- The deploy-branch images (v6.5.5-6-g60554ac) are the known-good fallback; tag that ScaderESP32 commit, e.g. `fleet-2026-12-01`.
- OTA back if a device misbehaves.
- shadeslanding (5.12.1) is several major versions behind. Read its saved config before updating; keep a USB flash in reserve.

### 8. Clean up

- Commit steps 1–3 (and 2 separately) to ScaderESP32 `main`; tag the release.
- Set the local `raftdevlibs/` copies back to `main` (or the pinned tags). Delete the `deploy/scader-2026-12-01` branches in RaftCore and RaftSysMods once no device runs that build.
- Update `README.md`: building now needs `DeviceTypeSources.json` to declare any new device type.

## Open questions

1. With steps 3.1 and 3.2, the Ethernet SysTypes have 10–11% free and ScaderOpener 7%. Is a RaftCore type-file switch (step 3.3, 25–35 KB) still worth doing?
2. Keep QoS 1 for `scaderOut`, or move to QoS 0?
3. Should `rfidfrontdoor` (ScaderRFID 5.10.1) and its SysType be brought into this repo?
4. Upstream, should the build **fail** rather than warn when a `DEV_TYPE_JSON_FILES` entry is not found? The current warning is easy to miss, and turned this into a confusing compile error far from the cause.

## Effort

| Step | Estimate |
|---|---|
| Step 1 | done |
| Step 2 | done (code); BTHome bench check still to do |
| Step 3.1 | done |
| Step 3.2 | done |
| Step 3.3 | about 1 day in RaftCore, including tests |
| Steps 4–5 | about 1 h |
| Rollout | spread over a few days, a few minutes per device plus observation |
