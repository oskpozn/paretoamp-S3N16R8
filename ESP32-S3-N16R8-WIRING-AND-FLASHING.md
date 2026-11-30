# Pareto Amp — ESP32-S3-N16R8 Wiring & Flashing Guide

Target environment: `amped-esp32s3-idf` (`ESP32-S3`, 16 MB Quad Flash, 8 MB Octal PSRAM, partition table [`pareto-amp/partitions_s3_16mb.csv`](file:///c:/Users/tuo/git/paretoamp-s3n8r16/pareto-amp/partitions_s3_16mb.csv)).

---

## 1. Hardware Wiring (`src/hal/boards/amped_s3.h`)

### I2S DAC (UDA1334A / PCM5100A)
- Power UDA1334A `VIN` from **`5V`** so its onboard 3.3 V regulator absorbs Wi-Fi current transients cleanly.
- If using an UDA1334A breakout with an active-HIGH `MUTE` pin, leave **`GPIO7`** disconnected (or tie UDA1334A `MUTE` to `GND`). Use `GPIO7` only for an external Class-D amp's active-HIGH enable (`SD`/`EN`) pin.

| Signal | ESP32-S3 Pin | Notes |
| --- | --- | --- |
| I2S `BCK` / `BCLK` | **`GPIO6`** | `HAL_PIN_I2S_BCK` |
| I2S `WS` / `WSEL` / `LRCK` | **`GPIO4`** | `HAL_PIN_I2S_WS` |
| I2S `DATA` / `DIN` | **`GPIO5`** | `HAL_PIN_I2S_DATA` |
| Amp Enable *(external amp only)* | **`GPIO7`** | `HAL_PIN_AMP_EN` (active HIGH) |
| WS2812B Status LED *(optional)* | **`GPIO9`** | `HAL_PIN_WS2812` |
| DAC `VIN` / `GND` | **`5V`** / **`GND`** | Common ground with ESP32-S3 |

### EC11 Rotary Encoder (`HAL_HAS_ENCODER = 1`, Internal Pull-Ups Enabled)
- Power breakout PCBs from **`3.3V`** (never `5V`). For bare mechanical EC11 encoders, tie common pins to `GND` and rely on internal pull-ups.

| EC11 Pin | ESP32-S3 Pin | Macro |
| --- | --- | --- |
| `CLK` (`A`) | **`GPIO12`** | `HAL_PIN_ENC_A` |
| `DT` (`B`) | **`GPIO13`** | `HAL_PIN_ENC_B` |
| `SW` (`KEY`) | **`GPIO14`** | `HAL_PIN_ENC_SW` |
| `GND` | **`GND`** | Common ground |
| `+` *(breakout PCB only)* | **`3.3V`** | Never connect `+` to `5V` |

### Reserved / Forbidden GPIOs on ESP32-S3-N16R8 (Do Not Assign)
- `GPIO 35, 36, 37`: **Octal PSRAM** (and `GPIO 26–32` flash/PSRAM lines)
- `GPIO 19, 20`: **Native USB D-/D+** (used by USB Audio / USB-Serial-JTAG)
- `GPIO 0, 3, 45, 46`: **Boot / Strapping pins**
- `GPIO 43, 44`: **UART0 TX/RX** (console/flash bridge if connected via UART port)

---

## 2. Option A — Quick Flash Using the Standalone Factory Binary (`0x0`)

Pre-built all-in-one factory binary (bootloader `0x0`, `partitions_s3_16mb.csv` `0x8000`, `ota_data_initial.bin` `0xf000`, firmware `0x20000`, and 3 MB Web UI + voice-prompts SPIFFS `0x820000`):
- File: `pareto-amp/dist/S3-Autoswitch-DLNA-Airplay-working.bin` (`11,665,408` bytes)
- SHA-256: `E874F7238898928CDCED39923429A6633159F5C3CFEC1F74387C674B70D35293`

> Note: Writing at `0x0` overwrites NVS (`0x9000`) with `0xFF`, clearing saved Wi-Fi/config on first boot. Replace `COM6` below with your board's serial port (`COM5`/`COM6`).

```powershell
# Optional full erase when moving from a different partition table
C:\Users\tuo\.platformio\penv\Scripts\python.exe -m esptool --chip esp32s3 --port COM6 --baud 460800 erase-flash

# Flash the complete standalone factory image at offset 0x0
C:\Users\tuo\.platformio\penv\Scripts\python.exe -m esptool --chip esp32s3 --port COM6 --baud 460800 write-flash 0x0 pareto-amp\dist\S3-Autoswitch-DLNA-Airplay-working.bin
```

---

## 3. Option B — Build & Flash from Source (PlatformIO)

### Prerequisites & Windows Build Notes
- Keep all 8 voice prompt `.mp3` clips present in `pareto-amp\data\audio\`.
- Keep `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` (`-Os`) active in `sdkconfig.amped-esp32s3-idf` to avoid a Windows `xtensa-esp32s3-elf-gcc` ICE (`esp_lcd_panel_rgb.c`). If a parallel compile ever hits an ICE, retry without cleaning using `-j 1`.

### Flash Commands (`COM6` — replace with `COM5` if needed)
```powershell
# 1. Build & flash bootloader, partitions_s3_16mb.csv, otadata, and firmware
C:\Users\tuo\AppData\Local\Programs\Python\Python313\python.exe -m platformio run -d C:\Users\tuo\git\paretoamp-s3n8r16\pareto-amp -e amped-esp32s3-idf -t upload --upload-port COM6

# 2. Build & flash the 3 MB SPIFFS filesystem (Web UI + voice prompts)
C:\Users\tuo\AppData\Local\Programs\Python\Python313\python.exe -m platformio run -d C:\Users\tuo\git\paretoamp-s3n8r16\pareto-amp -e amped-esp32s3-idf -t uploadfs --upload-port COM6

# 3. Monitor serial output (115200 baud)
C:\Users\tuo\AppData\Local\Programs\Python\Python313\python.exe -m platformio device monitor -e amped-esp32s3-idf --port COM6
```

---

## 4. Verification & First-Boot Setup

- **Expected serial boot checks:**
  - `SPI Flash Size : 16MB`
  - Partition table: `nvs 00009000`, `otadata 0000f000`, `phy_init 00011000`, `ota_0 00020000 (00400000)`, `ota_1 00420000 (00400000)`, `spiffs 00820000 (00300000)`
  - `Found 8MB PSRAM device` (`octal_psram`) → `SPI SRAM memory test OK`
  - `voice-cache: voice cache init complete: 1875456 bytes PSRAM across 8 slot(s)`
  - `encoder: up (A=12 B=13 SW=14, core 0, prio 4, poll=2ms timer)`
  - `wifi_init`: `tcpip mbox: 64`, `udp mbox: 32`, `tcp mbox: 32`, `tcp rx win: 32768`
  - In `Snapclient` (`Network`) mode with Auto-Switch enabled:
    - `dlna: SSDP listening on <IP>:1900`
    - `arb: arbitrator initialized (state=snapclient enabled=1 ...)`
    - `airplay: AirPlay 1 ready (<MAC>@<hostname> on port 5000)`
    - `Snap: Connected to snapserver 192.168.0.152:1704 (Hello sent)`
- **First-boot configuration:**
  - If Wi-Fi is not yet configured, connect to AP **`Geelen-Audio`** → `http://192.168.4.1/` → save Wi-Fi credentials.
  - Ensure Snapserver (`/etc/snapserver.conf` on `192.168.0.152`) uses `codec = pcm`, `sampleformat = 44100:16:2`, `buffer = 1000`, `chunk_ms = 20`.
  - Use the Web UI (`Overview` or `Mode`) or `POST /api/autoswitch` (`{"enabled": true|false}`) to toggle AirPlay 1 / DLNA auto-switching live without rebooting.
