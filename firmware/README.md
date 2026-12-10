# Compiled Firmware Release — ESP32-S3-N16R8 (16 MB Flash / 8 MB Octal PSRAM)

Full merged factory image (bootloader + 16 MB partition table + `ota_0` app + SPIFFS Web UI & voice clips):

| File | Size | SHA-256 | Description |
| --- | --- | --- | --- |
| `S3N16R8-Autoswitch-DLNA-Airplay-spotify.bin` | `11,665,408` bytes | `AD6DE9E2E290481BECA7366C99B18367317F5DC99F3DC5CBAEA4D9F03DBCC61C` | `v0.2.1.1-s3-spotify`: Snapcast, AirPlay 1, Spotify Connect, DLNA & Auto-Switch |
| `S3N16R8-USB-Audio-Autoswitch-48k.bin` | `11,665,408` bytes | `EC224934EE9A03F39B53AD9D35DCFA55D027FCC433125D50492D4E255985FC95` | `v0.2.5` (`feat/usb-low-latency` merged to `main`): Stereo USB UAC2 (`48 kHz` → `44.1 kHz`, `~22–26 ms` low-latency `4×128` DMA / `22 ms` prefill / `kUsbTargetFrames=440` / `SPK_INTERVAL_MS=6`), UI-switchable `[Audio]` 1 s heartbeat log (`default off`), `HAL_HAS_WS2812=0` (Status LED hidden on Overview), Spotify Connect iOS/Windows/Android fixes, `4 s` grace return, `±3%` encoder step, captive portal |
| `S3N16R8-USB-Audio-Autoswitch-44k1.bin` | `11,665,408` bytes | `B76032111A7780545293675986C07F5DF57CB2D1E96E0A6E77526AAD7D1ADF2F` | `v0.2.2-s3-usb-autoswitch`: Earlier `44.1 kHz` 1:1 (~43 ms) USB Auto-Switch test build (pre-onboarding update) |

## Flashing (from `0x0`)

> [!WARNING]
> Flashing a merged factory image at offset `0x0` erases NVS (Wi-Fi credentials, EQ presets, device name).

```bash
esptool --chip esp32s3 --port COM8 --baud 460800 write-flash 0x0 S3N16R8-USB-Audio-Autoswitch-48k.bin
```

Replace `COM5` with your board's serial port (for example `/dev/ttyACM0` or `/dev/ttyUSB0` on Linux/macOS).
