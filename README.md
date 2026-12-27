# Q25 Proximity Sensor Fix (HX32062SE)

Adaptive raw-ADC proximity sensor proxy HAL for the **Zinwa Q25** (`mt6789` / LineageOS / Android 14–17).

## Root Cause

Disassembly of the MediaTek RV55 SCP firmware (`hx32062se` overlay in `scp.img`), `/vendor/lib64/hw/sensors.mt6789.so`, and `/vendor/lib64/libhfmanager.so`, combined with live raw ADC sampling via `/dev/hf_manager`, revealed why the proximity sensor turns the screen off near the ear during calls and stays **permanently stuck at `0.0 cm`** afterward:

1. **Asymmetric `ps_autoadj` baseline tracker in SCP firmware:**
   - Static defaults in the SCP binary use `coef1 = 1050` (NEAR delta above baseline) and `coef2 = 650` (FAR delta above baseline), while the DTS table sets `ps_threshold_high = 3800`, `ps_threshold_low = 3300`.
   - When the sensor is active, `ps_autoadj` continuously **lowers** its tracked `min` whenever `ps_raw + 20 < min` for 5 consecutive 20 Hz samples (250 ms), but **never raises** `min` while active.
   - Live `ps_raw_data` measurements on the Q25 open air vary widely across ambient temperature / smudge / angle (`2108–2931`, reaching `5774–5799` under other conditions). Once `min` drops (for example to `2108`), `threshold_low` locks at `2778` (`2108 + 650`). Removing the phone from the ear leaves `ps_raw` above `2778`, so the SCP never emits `FAR` (`5.0 cm`) and stays stuck at `NEAR` (`0.0 cm`).
2. **Broken factory calibration path (`ps_cali.json`):**
   - `hx32062se_ps_config` validates `0 < data0 <= data1 < 65535` and programs `coef1 = data1` and `coef2 = 0.36 * data1`, giving an even worse release hysteresis than the uncalibrated constants (`0.36` vs `0.62`).
3. **Lack of gradation:**
   - Both the HX32062SE SCP driver and the Android Sensor HAL expose a binary (`0.0 cm` NEAR / `5.0 cm` FAR, `maxRange = 1.0`, `resolution = 1.0`) proximity sensor by design — the issue is not the lack of intermediate distances, it is the stuck state transition in SCP.
4. **Suspend-on-proximity overlay:**
   - `FrameworksResOverlayTarget.apk` sets `config_suspendWhenScreenOffDueToProximity = true`, so a stuck `NEAR` event can also push the device into suspend unless the monitor holds a scoped `PARTIAL_WAKE_LOCK` (`q25_prox_fix`) while proximity is active.

## How the Proxy HAL Works

`sensors.mt6789.so` is a lightweight (~18 KB) AArch64 proxy module loaded by `android.hardware.sensors-service.multihal` that wraps the device's stock MediaTek HAL (`sensors.mt6789.real.so`):

- **Zero regression for other sensors:** All 21 sensors (`get_sensors_list`, `batch`, `flush`, `poll`, etc.) are forwarded directly to `sensors.mt6789.real.so`.
- **Replaces only handle `8` (`hx32062se_ps`):** Filters out SCP proximity events from `real_dev->poll()` and drives proximity state from live 16-bit `RAW_DATA` (`action=6`, 20 Hz) via `/dev/hf_manager`:
  - **Median of 5 readings** before any decision, so isolated jumps neither trigger `NEAR` nor drag the baseline down (since v1.1.0).
  - **Dynamic baseline initialization** on sensor activation, from the first half second. If the sensor was off for less than 10 s, the previous baseline and state continue. After a longer pause with the sensor already covered, it reports `FAR` until it is uncovered once: the absolute level does not tell an ear from open air on this phone.
  - **Trigger NEAR:** `raw >= baseline + near_delta` (debounced).
  - **Normal release FAR:** `raw <= baseline + far_delta` (debounced).
  - **Anti-stuck peak-drop release:** If baseline crosstalk drifted upward while covered, releases to `FAR` and re-anchors `baseline = raw` once the signal drops by at least `max(release_drop_min, (peak - baseline) * release_drop_pct / 100)` and stabilizes within `plateau_tol` for `plateau_samples` samples.
  - **Slow downward tracking:** the baseline falls only to a level held for 1 s. Picking the phone up makes the signal dip for about 0.2 s, and following that dip left the sensor stuck at `NEAR` (since v1.1.1).
  - **Face-up rule:** after 1 s lying screen up (accelerometer), `NEAR` is neither reported nor kept. Covering the sensor on a table therefore reports `FAR` by design (since v1.1.1).
  - **Slow upward FAR tracking:** Adapts `baseline` upward when idle `FAR` readings remain stable below the NEAR threshold.
- **Hot-reload config & live telemetry:** Polls `/data/vendor/sensor/q25_prox.conf` (~500 ms) so threshold changes apply live without restarting the sensor HAL, and exports live ADC/threshold readings to `/data/vendor/sensor/q25_prox_live` while active.
- **Scoped wakelock:** Uses `libpower.so` (`acquire_wake_lock` / `release_wake_lock`) only while proximity is actively monitored during a call.

## Installation

### Option 1: Q25 Toolbox (recommended)
Install Q25 Toolbox (with Proximity Fix integration), open **Advanced settings**, switch the proximity fix on, reboot, and tune thresholds live while watching raw ADC values.

### Option 2: KernelSU / Magisk Module
1. Download `q25-proximity-fix-v1.1.2.zip` from [Releases](../../releases).
2. Flash it in KernelSU / Magisk Manager and reboot.
   - At install time, `customize.sh` automatically copies the device's own stock `/vendor/lib64/hw/sensors.mt6789.so` to `sensors.mt6789.real.so` inside the module (proprietary vendor binaries are never redistributed).

## Configuration (`/data/vendor/sensor/q25_prox.conf`)

| Key | Default | Description |
|---|---:|---|
| `near_delta` | `1250` | Counts above baseline required to report `NEAR` |
| `far_delta` | `240` | Counts above baseline for normal `FAR` release |
| `near_debounce` | `2` | Consecutive `NEAR` samples (~50 ms each); values below 4 count as 4 |
| `far_debounce` | `2` | Consecutive `FAR` samples |
| `release_drop_min` | `320` | Minimum count drop from peak to trigger anti-stuck `FAR` release |
| `release_drop_pct` | `45` | Minimum % drop of `(peak - baseline)` for anti-stuck release |
| `plateau_tol` | `80` | Max count spread for plateau stability during anti-stuck release; at least `near_delta / 4` |
| `plateau_samples` | `5` | Consecutive plateau samples required |
| `far_up_tol` | `40` | Stability window for slow upward baseline drift while `FAR`; at least `near_delta / 4` |
| `far_up_samples` | `16` | Stable samples required before moving the `FAR` baseline a quarter of the way up |

Presets available in Q25 Toolbox:
- **Sensitive:** `near_delta=380`, `far_delta=180`, `release_drop_min=240`, `release_drop_pct=40`
- **Balanced (Default):** `near_delta=1250`, `far_delta=240`, `release_drop_min=320`, `release_drop_pct=45`
- **Conservative:** `near_delta=1500`, `far_delta=320`, `release_drop_min=420`, `release_drop_pct=50`

## Building from Source

Requires Android NDK (`aarch64-linux-android34-clang`):

```bash
./scripts/build_ksu_module.sh
```

This runs the decision tests (`tests/`, synthetic signals), compiles `src/sensors_proxy.c` and writes the zip to `dist/`.

`TRACE=1 ./scripts/build_ksu_module.sh` builds a recording variant that logs every reading, readable without root:
`adb logcat -s Q25ProxFix`. Fields: `T raw level baseline near | word1 word2 | accelerometer | light`.

To monitor live ADC readings over ADB:

```bash
python3 scripts/probe_proximity_adb.py live
```
