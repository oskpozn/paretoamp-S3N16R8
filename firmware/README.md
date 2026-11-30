# Compiled Firmware Release — ESP32-S3-N16R8 (16 MB Flash / 8 MB Octal PSRAM)

Full merged factory image (bootloader + 16 MB partition table + `ota_0` app + SPIFFS Web UI & voice clips):

| File | Size | SHA-256 |
| --- | --- | --- |
| `S3-Autoswitch-DLNA-Airplay-spotify.bin` | `11,665,408` bytes | `3CBF4DAB8CBFA2880BBE680438E710C867F2D6498A26285F2263711D770F4362` |

## Flashing (from `0x0`)

> [!WARNING]
> Flashing the merged factory image at offset `0x0` erases NVS (Wi-Fi credentials, EQ presets, device name).

```bash
esptool --chip esp32s3 --port COM5 --baud 460800 write-flash 0x0 S3-Autoswitch-DLNA-Airplay-spotify.bin
```

Replace `COM5` with your board's serial port (for example `/dev/ttyACM0` or `/dev/ttyUSB0` on Linux/macOS).
