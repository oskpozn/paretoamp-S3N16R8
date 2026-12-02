# Pareto Amp — Release Notes: `v0.2.2-s3-usb-autoswitch` (`44.1 kHz` & `48 kHz` Low-Latency USB Audio + Auto-Switch)

This release adds **low-latency (~43 ms) USB Audio Class 2.0 (UAC2) stereo playback** over the ESP32-S3-N16R8 native USB OTG PHY (`GPIO 19/20`, internal USB-Serial-JTAG released when USB mode starts) while keeping the UART bridge (`CH343`, `GPIO 43/44`) dedicated to console logs and firmware flashing, along with a dedicated **USB + Auto-Switch** arbitration mode.

Two prebuilt factory firmware variants are included. **Source default on `feat/usb-autoswitch` is `48 kHz` (`S3-USB-Audio-Autoswitch-48k.bin`)**, which avoids Windows shared-mixer resampling latency; the native `44.1 kHz` 1:1 variant is also provided.

---

## Firmware Variants (`11,665,408` bytes each, flash at `0x0`)

| Binary | USB Host Rate | Internal I2S / DSP Rate | End-to-End Latency | Best For | SHA-256 |
| --- | --- | --- | --- | --- | --- |
| [`firmware/S3-USB-Audio-Autoswitch-48k.bin`](firmware/S3-USB-Audio-Autoswitch-48k.bin) *(default, `v0.2.3`)* | `48,000 Hz` 16-bit stereo | `44,100 Hz` (Q16.16 resampler + `±2000 ppm` USB async feedback) | `~43 ms` (`23 ms` DMA + `20 ms` ring) | Lowest host-to-DAC latency on Windows (`48 kHz` native mixer rate), USB default after fresh flash + extended Wi-Fi onboarding & `.local/` redirect | `5701AE2C6028F7CE40C37BAD72BC11E2D7EEB2B029D759EFCB1D37FC0DDA7E9C` |
| [`firmware/S3-USB-Audio-Autoswitch-44k1.bin`](firmware/S3-USB-Audio-Autoswitch-44k1.bin) *(legacy `v0.2.2`)* | `44,100 Hz` 16-bit stereo | `44,100 Hz` (1:1 bit-exact passthrough inside `±1800` frames) | `~43 ms` (`23 ms` DMA + `20 ms` ring) | Earlier `44.1 kHz` bit-exact test image (pre-onboarding update) | `B76032111A7780545293675986C07F5DF57CB2D1E96E0A6E77526AAD7D1ADF2F` |

> **USB Descriptor Versioning:** `.bcdDevice` is `0x0101` on `44k1` and `0x0102` on `48k` so Windows cleanly refreshes the UAC2 clock descriptor when swapping between the two binaries.

---

## Key Features & Fixes

1. **Low-Latency USB Pipeline (`~288 ms → ~43 ms`)**
   - In `AudioSource::Usb`, [idf_main.cpp](pareto-amp/src/idf_main.cpp) configures `I2S` with `8 × 128 = 1,024` frames (`~23.2 ms` DMA queue), keeping non-USB modes on `16 × 512` (`~186 ms`).
   - Added `AudioEngine::setDmaLatencyMs()` / `dmaLatencyMs()` so AirPlay's NTP/RTP playtime sync gate stays aligned when triggered under `USB + Auto-Switch`.
   - Set USB prefill/low-water to `50 ms / 10 ms` (`kUsbPrefillMs = 50`, `kUsbLowWaterMs = 10`) and steady-state `kUsbTargetFrames = 900` (`~20.4 ms` ring fill) gated on `isOutputActive()`, with ring-paced async feedback (`-(err * 1500) / 1024`, `±2000 ppm`) and gentle `±2000 ppm` software drift fallback.

2. **Stereo Speaker-Only USB Soundcard & Friendly Name Identity**
   - Configured `usb_device_uac` (TinyUSB) as a stereo speaker (`CONFIG_UAC_SPEAKER_CHANNEL_NUM=2`, `CONFIG_UAC_MIC_CHANNEL_NUM=0` — microphone removed).
   - Exposes the device's **Friendly Name** (`device_name`, e.g. `Głośniki (Pareto Amp)`) and Wi-Fi MAC serial via custom UAC USB string descriptors (`uac_device_set_identity()`).

3. **USB + Auto-Switch Toggle (`Mode` & `Overview`)**
   - Added a **USB + Auto-Switch** slider in USB mode (`/api/state`, `/api/autoswitch`, NVS `usb_auto_sw`):
     - **OFF (Soundcard-only):** Standalone PC USB soundcard; Snapclient, AirPlay 1, Spotify Connect, and DLNA remain idle/unarmed.
     - **ON (USB default + Auto-Switch):** USB is the default owner; **Snapclient stays continuously connected** and preempts USB on non-silent Snapcast PCM (releasing back to USB after ~3 s of silence). Spotify Connect, AirPlay 1, and DLNA gate/mute USB and return via the 8-second `GraceWait → Usb` timer.

4. **Burp / Dropout Fixes**
   - Replaced `uxTaskGetSystemState()` in `pareto-amp/src/idf_cpu_sampler.cpp` (which suspended FreeRTOS scheduling for `4.3–6.1 ms` every `1,000 ms` scanning all 27 task stacks and dropped 3–4 USB ISO OUT packets/sec) with O(1) `ulTaskGetIdleRunTimeCounterForCore()` + `portGET_RUN_TIME_COUNTER_VALUE()`.
   - Drained `tud_audio_n_read` directly in `tud_audio_rx_done_isr`, bumped `CONFIG_UAC_SPK_NEW_PLAY_INTERVAL` to `100 ms`, and moved `usb_pump` / `StreamBuffer` buffers to static DRAM/PSRAM (`kPcmSbBytes = 24 KiB`).

5. **USB Default Source After Flashing & Extended Wi-Fi Onboarding (`v0.2.3`)**
   - **Fresh-flash default mode = USB (`AudioSource::Usb`):** `ConfigManager::resetToDefaults()`, legacy NVS source fallback migration in [idf_config_manager.cpp](pareto-amp/src/idf_config_manager.cpp), and `handle_source` fallback in [idf_http_server.cpp](pareto-amp/src/idf_http_server.cpp) prioritize `AudioSource::Usb` on `#if HAL_HAS_USB_AUDIO` builds.
   - **Extended Wi-Fi Setup Panel (`SETUP_HTML` & `#/wifi` SPA):** Added **Hostname**, **Slave friendly name to hostname** toggle/slider (syncs Friendly Name to Hostname and locks/unlocks it cleanly), **Friendly name**, **Snapserver** (`host` or `host:port`, default `1704`), and **Keep USB soundcard active by default; mute USB when Snapcast, AirPlay 1, DLNA, or Spotify plays** (pre-enabled in AP onboarding so USB + Auto-Switch is active immediately after reboot, and switching `AudioSource::Usb` on save).
   - **Zero-ARP `.local/` Auto-Redirect:** `POST /api/wifi/commit` applies the identity, Snapserver, and USB Auto-Switch fields before reboot and returns `http://<hostname>.local/`, while both the AP captive portal and `#/wifi` probe and redirect directly to `http://<hostname>.local/`.

---

## Flashing (from `0x0`)

```bash
# 44.1 kHz native 1:1 (~43 ms):
esptool --chip esp32s3 --port COM8 --baud 460800 write-flash 0x0 firmware/S3-USB-Audio-Autoswitch-44k1.bin

# 48 kHz Windows host → 44.1 kHz I2S (~43 ms):
esptool --chip esp32s3 --port COM8 --baud 460800 write-flash 0x0 firmware/S3-USB-Audio-Autoswitch-48k.bin
```
