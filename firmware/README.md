# Compiled Firmware Release — ESP32-S3-N16R8 (16 MB Flash / 8 MB Octal PSRAM)

Full merged factory image (bootloader + 16 MB partition table + `ota_0` app + SPIFFS Web UI & voice clips):

| File | Size | SHA-256 | Description |
| --- | --- | --- | --- |
| `S3-Autoswitch-DLNA-Airplay-spotify.bin` | `11,665,408` bytes | `AD6DE9E2E290481BECA7366C99B18367317F5DC99F3DC5CBAEA4D9F03DBCC61C` | `v0.2.1.1-s3-spotify`: Snapcast, AirPlay 1, Spotify Connect, DLNA & Auto-Switch |
| `S3-USB-Audio-Autoswitch-44k1.bin` | `11,665,408` bytes | `2D710273173C1C9EB397F2B41D8C3CFA4ECBAA53FDA070412416CA58EC86680C` | `v0.2.2-s3-usb-autoswitch`: Stereo USB UAC2 (`44.1 kHz` 1:1) + USB Auto-Switch |
| `S3-USB-Audio-Autoswitch-48k.bin` | `11,665,408` bytes | `A79378A4A1DEE455254131CFCC7BBFFE07A2EB6FA3D110E347FD102202A94216` | `v0.2.2-s3-usb-autoswitch`: Stereo USB UAC2 (`48 kHz` host → `44.1 kHz` I2S) + USB Auto-Switch |

## Flashing (from `0x0`)

> [!WARNING]
> Flashing a merged factory image at offset `0x0` erases NVS (Wi-Fi credentials, EQ presets, device name).

```bash
esptool --chip esp32s3 --port COM8 --baud 460800 write-flash 0x0 S3-USB-Audio-Autoswitch-48k.bin
```

Replace `COM5` with your board's serial port (for example `/dev/ttyACM0` or `/dev/ttyUSB0` on Linux/macOS).
