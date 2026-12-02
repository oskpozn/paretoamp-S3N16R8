# Pareto Amp — Release Notes: `v0.2.2-s3-usb-autoswitch` (ESP32-S3-N16R8 USB Soundcard + Auto-Switch)

This release adds **USB Audio Class 2.0 (UAC2) stereo playback** over the ESP32-S3's native USB OTG PHY (`GPIO 19/20`, internal USB-Serial-JTAG released when USB mode starts) while leaving the UART bridge (`CH343`, `GPIO 43/44`) dedicated to console logs and flashing, plus a dedicated **USB + Auto-Switch** arbitration mode.

---

## Key Features

1. **Stereo Speaker-Only USB Soundcard (`44.1 kHz / 16-bit`)**
   - Uses `usb_device_uac` (TinyUSB) configured as a 2-channel speaker (`CONFIG_UAC_SPEAKER_CHANNEL_NUM=2`, `CONFIG_UAC_MIC_CHANNEL_NUM=0` — microphone interface removed).
   - Advertises the configured **Friendly Name** (`device_name`, e.g. `Głośniki (Pareto Amp)`) and the device's Wi-Fi MAC serial via custom UAC USB string descriptors (`uac_device_set_identity()`).
   - Native `44,100 Hz` 1:1 passthrough into `AudioEngine` with ring-paced USB async feedback (`uac_device_set_feedback_ppm()`, `-2000..+2000 ppm`) and software drift fallback.

2. **USB + Auto-Switch Toggle (`Mode` & `Overview`)**
   - Added a **USB + Auto-Switch** slider in USB mode (`/api/state`, `/api/autoswitch`, NVS `usb_auto_sw`):
     - **OFF (Soundcard-only):** USB acts as a standalone PC soundcard; Snapclient, AirPlay 1, Spotify Connect, and DLNA remain idle/unarmed.
     - **ON (USB default + Auto-Switch):** USB is the default owner; **Snapclient stays connected at all times** and claims audio output automatically when non-silent Snapcast PCM arrives (releasing back to USB after ~3 s of silence). Spotify Connect, AirPlay 1, and DLNA mute/gate USB and release via the 8-second `GraceWait → Usb` timer.

3. **Stability & Audio Glitch Fixes**
   - Replaced `uxTaskGetSystemState()` in `idf_cpu_sampler.cpp` (which froze FreeRTOS scheduling for `4.3–6.1 ms` every 1,000 ms scanning all 27 task stacks and dropped 3–4 USB ISO OUT packets/sec) with O(1) `ulTaskGetIdleRunTimeCounterForCore()` + `portGET_RUN_TIME_COUNTER_VALUE()`.
   - Raised USB prefill/low-water to `280 ms / 40 ms` (`kUsbPrefillMs = 280`, `kUsbLowWaterMs = 40`, `kUsbTargetFrames = 4500` gated on `isOutputActive()`) so cold start and DMA burst fills (`16 × 512 = 8,192` frames ≈ `186 ms`) never bounce below `low_water` into a `rebuffer` loop.
   - Drained `tud_audio_n_read` directly in `tud_audio_rx_done_isr` to eliminate the single-`spk_buf` race, bumped `CONFIG_UAC_SPK_NEW_PLAY_INTERVAL` to `100 ms`, and moved `usb_pump` / `StreamBuffer` buffers to static DRAM/PSRAM storage (`kPcmSbBytes = 24 KiB`).

---

## Flashable Factory Binary

- [`firmware/S3-USB-Audio-Autoswitch-44k1.bin`](firmware/S3-USB-Audio-Autoswitch-44k1.bin) (`11,665,408` bytes)
- SHA-256: `2D710273173C1C9EB397F2B41D8C3CFA4ECBAA53FDA070412416CA58EC86680C`
- Flash from `0x0`:
  ```bash
  esptool --chip esp32s3 --port COM8 --baud 460800 write-flash 0x0 firmware/S3-USB-Audio-Autoswitch-44k1.bin
  ```
