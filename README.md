# Pareto Amp — ESP32-S3 (AirPlay 1, Spotify Connect, DLNA & Auto-Switch)

**Licence:** GPL-3.0-or-later — [COPYING](COPYING), [docs/licensing.md](docs/licensing.md).

I encountered [geelenaudio/paretoamp](https://github.com/geelenaudio/paretoamp) and found the firmware absolutely fascinating. Upon flashing it on a board, everything worked out of the box — the Web UI is clean and responsive, and the parametric EQ is the best I have worked with.

I decided to adapt the solution to my existing **Snapcast** home audio setup. I own two types of ESP32 boards wired to **UDA1334A** I2S DACs and **EC11** rotary encoders:
- **ESP32-S3 (N16R8 / N8R16, Octal PSRAM)** — *this repository (`amped-esp32s3-idf`)*
- **ESP32-WROVER (4 MB Flash / 4 MB PSRAM)** — companion repository: [oskpozn/paretoamp-wrover-4mb](https://github.com/oskpozn/paretoamp-wrover-4mb)

The 4 MB WROVER target has tight flash and internal DRAM limits, so cuts and memory offloads are substantial there. Because the ESP32-S3 has ample Flash (`16 MB`) and Octal PSRAM (`8 MB`), I ported **AirPlay 1 (RAOP)** and **Spotify Connect (`cspot`)** from [sle118/squeezelite-esp32](https://github.com/sle118/squeezelite-esp32) directly onto the device and wired them together with **DLNA** inside an **in-place Auto-Switcher** on top of Snapclient. After succeeding on S3, I backported AirPlay 1 and Spotify Connect to the 4 MB WROVER as well (excluding DLNA from the WROVER Auto-Switcher to preserve DRAM), and enabled **EC11 rotary encoder** support for master output volume and mute across both boards.

---

## Architecture & Audio Pipeline

### 1. Snapcast Server vs. Direct Protocols & Audio Output Pipe

In day-to-day operation (`Snapcast / Network` mode), the board stays connected to your home **Snapserver** (which feeds **MPD**, **spotifyd**, and **AirPlay 2** in multi-room sync) while simultaneously listening for direct connections from phones or laptops via **AirPlay 1**, **Spotify Connect (`cspot`)**, or **DLNA**. Standalone modes can also be selected in the Web UI.

```mermaid
flowchart LR
    subgraph LAN["Home Network Inputs"]
        subgraph SNAP_SRC["Snapserver Multi-Room Sources"]
            MPD["MPD"]
            SPOTIFYD["spotifyd"]
            AP2["AirPlay 2 (shairport-sync)"]
            SNAPSRV["Snapserver (:1704 PCM 44.1kHz)"]
            MPD --> SNAPSRV
            SPOTIFYD --> SNAPSRV
            AP2 --> SNAPSRV
        end

        subgraph DIRECT_SRC["Direct Client Protocols (to ESP32-S3)"]
            AP1["AirPlay 1 (_raop._tcp:5000)"]
            CSPOT["Spotify Connect (cspot ZeroConf)"]
            DLNA["DLNA / UPnP (SSDP:1900)"]
            USB["USB Audio (UAC Gadget)"]
        end
    end

    subgraph MODE["Mode Select (Web UI / Boot)"]
        NET_MODE["Snapcast (Network) + Auto-Switch"]
        STANDALONE["Standalone Modes (AirPlay 1 / Spotify / DLNA / USB / Test Tone)"]
    end

    SNAPSRV -->|"TCP Raw PCM"| NET_MODE
    AP1 --> NET_MODE
    CSPOT --> NET_MODE
    DLNA --> NET_MODE

    AP1 -.-> STANDALONE
    CSPOT -.-> STANDALONE
    DLNA -.-> STANDALONE
    USB -.-> STANDALONE

    subgraph PIPE["ESP32-S3 Audio Pipe (44.1 kHz / 16-bit Stereo)"]
        RING["AudioEngine Ring Buffer (88,200 frames in Octal PSRAM)"]
        PEQ["10-Band Software Parametric EQ"]
        VOL["Master Volume & Mute"]
        I2S["I2S TX DMA (BCK=6, WS=4, DATA=5)"]
        DAC["UDA1334A I2S DAC -> Line Out"]
        RING --> PEQ --> VOL --> I2S --> DAC
    end

    ENC["EC11 Rotary Encoder (GPIO12/13/14): Rotate +/-1% Vol, Click Mute"] --> VOL
    WEBUI["Web UI / Active Protocol Volume"] --> VOL

    NET_MODE --> RING
    STANDALONE --> RING
```

### 2. In-Place Auto-Switching (`Network` Mode on ESP32-S3)

On ESP32-S3 (`16 MB` Flash / `8 MB` Octal PSRAM), **all three direct protocols** (**AirPlay 1**, **Spotify Connect**, and **DLNA**) coexist in `Network` mode alongside Snapclient. When you cast directly to the board, `AudioArbitrator` cleanly disconnects Snapclient without rebooting, switches prefill latency for the active stream, and holds an **8-second grace period** after pause/stop before resuming Snapclient:

```mermaid
stateDiagram-v2
    [*] --> Snapclient: "Boot in Network Mode (prefill 750ms)"

    Snapclient --> AirPlay1: "RAOP SETUP / STREAM"
    Snapclient --> SpotifyConnect: "cspot PLAYBACK_START / PLAY"
    Snapclient --> DLNA: "UPnP SOAP Play"

    note right of AirPlay1: Snapclient disconnected (3s cooldown), prefill 240ms
    note right of SpotifyConnect: Snapclient disconnected (3s cooldown), prefill 300ms
    note right of DLNA: Snapclient disconnected (3s cooldown)

    AirPlay1 --> SpotifyConnect: "Preempts current stream"
    SpotifyConnect --> AirPlay1: "Preempts current stream"
    DLNA --> SpotifyConnect: "Preempts current stream"
    DLNA --> AirPlay1: "Preempts current stream"
    AirPlay1 --> DLNA: "Preempts current stream"
    SpotifyConnect --> DLNA: "Preempts current stream"

    AirPlay1 --> GraceWait_8s: "Pause / Teardown"
    SpotifyConnect --> GraceWait_8s: "Pause / Stop / Disc"
    DLNA --> GraceWait_8s: "SOAP Stop / Track End"

    GraceWait_8s --> AirPlay1: "Resumed before 8s"
    GraceWait_8s --> SpotifyConnect: "Resumed before 8s"
    GraceWait_8s --> DLNA: "Resumed before 8s"
    GraceWait_8s --> Snapclient: "8s expired -> stop session, restore 750ms prefill"
```

---

## Hardware Wiring (ESP32-S3-N16R8 + UDA1334A + EC11 Encoder)

Full details: [ESP32-S3-N16R8-WIRING-AND-FLASHING.md](ESP32-S3-N16R8-WIRING-AND-FLASHING.md).

### I2S DAC (UDA1334A / PCM5100A)

| Signal | ESP32-S3 Pin | Notes |
| --- | --- | --- |
| `VIN` | **`5V`** | Use `5V` so the UDA1334A onboard 3.3 V regulator absorbs Wi-Fi transients |
| `GND` | **`GND`** | Common ground with ESP32-S3 |
| `BCLK` (`BCK`) | **`GPIO6`** | `HAL_PIN_I2S_BCK` |
| `WSEL` (`WS` / `LRCK`) | **`GPIO4`** | `HAL_PIN_I2S_WS` |
| `DIN` (`DATA`) | **`GPIO5`** | `HAL_PIN_I2S_DATA` |
| Amp Enable *(external Class-D amp only)* | **`GPIO7`** | Leave disconnected on UDA1334A (or tie UDA1334A `MUTE` to `GND`) |
| WS2812B LED *(optional)* | **`GPIO9`** | `HAL_PIN_WS2812` |

### EC11 Rotary Encoder (`HAL_HAS_ENCODER = 1`)

- Power breakout PCBs from **`3.3V`** (never `5V`). For bare mechanical EC11 encoders, tie common pins to `GND` (`GPIO_PULLUP_ENABLE` is enabled in firmware).
- **Rotate:** adjusts master volume (`±1%` per detent). **Short press:** toggles mute.

| EC11 Pin | ESP32-S3 Pin | Macro |
| --- | --- | --- |
| `CLK` (`A`) | **`GPIO12`** | `HAL_PIN_ENC_A` |
| `DT` (`B`) | **`GPIO13`** | `HAL_PIN_ENC_B` |
| `SW` (`KEY`) | **`GPIO14`** | `HAL_PIN_ENC_SW` |
| `GND` | **`GND`** | Common ground |
| `+` *(breakout PCB only)* | **`3.3V`** | Never connect to `5V` |

### Forbidden / Reserved GPIOs on ESP32-S3-N16R8
- `GPIO 35, 36, 37` (Octal PSRAM) · `GPIO 19, 20` (USB D-/D+) · `GPIO 0, 3, 45, 46` (boot strapping) · `GPIO 43, 44` (UART0).

---

## Flashing Guide

### Option A — Flash the Pre-Compiled Binary (Fastest, No Build Tools Needed)

Ready-to-flash merged factory image (`bootloader` + `partitions_s3_16mb.csv` + `ota_data` + `app` + `SPIFFS` Web UI & 8 voice prompts):

- Binary: [`firmware/S3-Autoswitch-DLNA-Airplay-spotify.bin`](firmware/S3-Autoswitch-DLNA-Airplay-spotify.bin) (`11,665,408` bytes)
- SHA-256: `3CBF4DAB8CBFA2880BBE680438E710C867F2D6498A26285F2263711D770F4362`

> Flashing at offset `0x0` overwrites NVS (`0x9000`), clearing any previous Wi-Fi credentials or presets. Replace `COM5` with your port (`/dev/ttyACM0` or `/dev/ttyUSB0` on Linux/macOS).

```sh
pip install esptool
esptool --chip esp32s3 --port COM5 --baud 460800 erase-flash
esptool --chip esp32s3 --port COM5 --baud 460800 write-flash 0x0 firmware/S3-Autoswitch-DLNA-Airplay-spotify.bin
```

### Option B — Clone & Build from Source (PlatformIO)

Use Python 3.11–3.13 with pinned PlatformIO Core `6.1.19` and `littlefs-python` / `fatfs-ng` (avoid `platformio==6.2.0` due to an SCons link conflict with `pioarduino 55.03.37`). Keep all 8 `.mp3` clips in `pareto-amp/data/audio/` and keep `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` (`-Os`) enabled in `sdkconfig.amped-esp32s3-idf`.

```sh
git clone https://github.com/oskpozn/paretoamp-S3N8R16.git
cd paretoamp-S3N8R16/pareto-amp

# Flash firmware (bootloader, partitions, otadata, app) and SPIFFS separately:
pio run -e amped-esp32s3-idf -t upload --upload-port COM5
pio run -e amped-esp32s3-idf -t uploadfs --upload-port COM5
```

> Run `-t upload` and `-t uploadfs` as **two separate commands** (combining both `-t` flags in one `pio run` call causes PlatformIO to execute only the last target).

---

## First-Boot Setup

1. Connect to the open Wi-Fi hotspot **`Geelen-Audio`**, open `http://192.168.4.1/`, and save your home Wi-Fi credentials.
2. In the Web UI (`Mode` / `Overview`), select **Snapcast**, enter your Snapserver host/port (for example `192.168.0.152:1704`), and enable **Auto-switch**.
3. Configure Snapserver (`/etc/snapserver.conf`) for uncompressed PCM:
   ```ini
   codec = pcm
   sampleformat = 44100:16:2
   buffer = 1000
   chunk_ms = 20
   ```

---

## Change Logs & Documentation

- [CHANGES-SPOTIFY-S3-AND-SQUEEZELITE.md](CHANGES-SPOTIFY-S3-AND-SQUEEZELITE.md) — Spotify Connect (`cspot` / `bell` / `login5`) port from `sle118/squeezelite-esp32` and S3 build notes
- [CHANGES-AUTOSWITCH-DLNA-AIRPLAY.md](CHANGES-AUTOSWITCH-DLNA-AIRPLAY.md) — AirPlay 1 (`raop`), `AudioArbitrator`, and partition updates
- [ESP32-S3-N16R8-WIRING-AND-FLASHING.md](ESP32-S3-N16R8-WIRING-AND-FLASHING.md) — Detailed wiring and bring-up verification checks
- [Operating guide](docs/operating_guide.md) · [EQ guide](docs/eq.md) · [API reference](docs/api.md) · [Hardware variants](docs/hardware/README.md)
