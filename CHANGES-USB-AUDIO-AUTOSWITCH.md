# Pareto Amp — Release Notes: `v0.2.2-s3-usb-autoswitch` (`44.1 kHz` & `48 kHz` USB Audio + Auto-Switch)

This release adds **USB Audio Class 2.0 (UAC2) stereo playback** over the ESP32-S3-N16R8 native USB OTG PHY (`GPIO 19/20`, internal USB-Serial-JTAG released when USB mode starts) while keeping the UART bridge (`CH343`, `GPIO 43/44`) dedicated to console logs and firmware flashing, along with a dedicated **USB + Auto-Switch** arbitration mode.

Two prebuilt factory firmware variants are included so you can evaluate either **native `44.1 kHz` 1:1 passthrough** or **`48 kHz` Windows host audio (`48,000 Hz → 44,100 Hz` resampling)** side by side.

---

## Firmware Variants (`11,665,408` bytes each, flash at `0x0`)

| Binary | USB Host Rate | Internal I2S / DSP Rate | Best For | SHA-256 |
| --- | --- | --- | --- | --- |
| [`firmware/S3-USB-Audio-Autoswitch-44k1.bin`](firmware/S3-USB-Audio-Autoswitch-44k1.bin) | `44,100 Hz` 16-bit stereo | `44,100 Hz` (1:1 bit-exact passthrough inside `±1800` frames) | Native bit-exact `44.1 kHz` playback without host/device sample-rate conversion | `2D710273173C1C9EB397F2B41D8C3CFA4ECBAA53FDA070412416CA58EC86680C` |
| [`firmware/S3-USB-Audio-Autoswitch-48k.bin`](firmware/S3-USB-Audio-Autoswitch-48k.bin) | `48,000 Hz` 16-bit stereo | `44,100 Hz` (Q16.16 resampler + `±2000 ppm` USB async feedback) | Windows `48 kHz` default compatibility (avoids Windows shared-mixer `48→44.1 kHz` SRC) while keeping UDA1334A/I2S & Snap/Spotify/AirPlay at `44.1 kHz` | `A79378A4A1DEE455254131CFCC7BBFFE07A2EB6FA3D110E347FD102202A94216` |

> **USB Descriptor Versioning:** `.bcdDevice` was bumped (`0x0101` for `44k1`, `0x0102` for `48k`) so Windows re-reads the updated UAC2 clock descriptor cleanly when switching between `44.1 kHz` and `48 kHz` builds.

---

## Key Features & Fixes

1. **Stereo Speaker-Only USB Soundcard & Friendly Name Identity**
   - Configured `usb_device_uac` (TinyUSB) as a stereo speaker (`CONFIG_UAC_SPEAKER_CHANNEL_NUM=2`, `CONFIG_UAC_MIC_CHANNEL_NUM=0` — microphone removed).
   - Exposes the device's **Friendly Name** (`device_name`, e.g. `Głośniki (Pareto Amp)`) and Wi-Fi MAC serial via custom UAC USB string descriptors (`uac_device_set_identity()`).
   - Ring-paced USB asynchronous feedback EP (`uac_device_set_feedback_ppm()`, `-2000..+2000 ppm` replacing `FIFO_COUNT`), plus gentle `±2000 ppm` software drift compensation in `idf_usb_audio.cpp`.

2. **USB + Auto-Switch Toggle (`Mode` & `Overview`)**
   - Added a **USB + Auto-Switch** slider in USB mode (`/api/state`, `/api/autoswitch`, NVS `usb_auto_sw`):
     - **OFF (Soundcard-only):** Standalone PC USB soundcard; Snapclient, AirPlay 1, Spotify Connect, and DLNA remain idle/unarmed.
     - **ON (USB default + Auto-Switch):** USB is the default owner; **Snapclient stays continuously connected** and preempts USB on non-silent Snapcast PCM (releasing back to USB after ~3 s of silence). Spotify Connect, AirPlay 1, and DLNA gate/mute USB and return via the 8-second `GraceWait → Usb` timer.

3. **Burp / Dropout & Buffer Fixes (Applied to Both `44.1 kHz` & `48 kHz`)**
   - Replaced `uxTaskGetSystemState()` in `pareto-amp/src/idf_cpu_sampler.cpp` (which suspended FreeRTOS scheduling for `4.3–6.1 ms` every `1,000 ms` scanning all 27 task stacks and dropped 3–4 USB ISO OUT packets/sec) with O(1) `ulTaskGetIdleRunTimeCounterForCore()` + `portGET_RUN_TIME_COUNTER_VALUE()`.
   - Raised USB prefill/low-water to `280 ms / 40 ms` (`kUsbPrefillMs = 280`, `kUsbLowWaterMs = 40`, `kUsbTargetFrames = 4500` gated on `isOutputActive()`) so cold starts and `rebuffer` recovery exceed the `16 × 512 = 8,192`-frame (`~186 ms`) I2S DMA hardware queue without oscillating.
   - Drained `tud_audio_n_read` directly in `tud_audio_rx_done_isr`, bumped `CONFIG_UAC_SPK_NEW_PLAY_INTERVAL` to `100 ms`, and moved `usb_pump` / `StreamBuffer` buffers to static DRAM/PSRAM (`kPcmSbBytes = 24 KiB`).

---

## Flashing (from `0x0`)

```bash
# 48 kHz USB host build:
esptool --chip esp32s3 --port COM8 --baud 460800 write-flash 0x0 firmware/S3-USB-Audio-Autoswitch-48k.bin

# 44.1 kHz native 1:1 build:
esptool --chip esp32s3 --port COM8 --baud 460800 write-flash 0x0 firmware/S3-USB-Audio-Autoswitch-44k1.bin
```
