# Pareto Amp — ESP32-S3-N16R8 Workspace Rules

## Build & Flash Environment (Windows / PowerShell)
- **Workspace root:** `C:\Users\tuo\git\paretoamp\pareto-amp`
- **PlatformIO CLI:** `C:\Users\tuo\AppData\Local\Programs\Python\Python313\python.exe -m platformio`
- **Target environment:** `amped-esp32s3-idf`
- **Target serial port:** `COM6`
- **Windows GCC ICE workaround:** Keep `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` (`-Os`) in `sdkconfig.amped-esp32s3-idf` to avoid `xtensa-esp32s3-elf-gcc` segmentation faults in `esp_lcd_panel_rgb.c`. If a parallel build hits an ICE, retry without cleaning using `-j 1`.

## Hardware Invariants (ESP32-S3-N16R8)
- **Memory:** 16 MB Quad Flash (`partitions_s3_16mb.csv`, 4 MiB `ota_0`/`ota_1`, 3 MiB `spiffs`) + 8 MB Octal PSRAM (`CONFIG_SPIRAM_MODE_OCT=y`).
- **Verified Pinout (`src/hal/boards/amped_s3.h`):**
  - I2S UDA1334A: `HAL_PIN_I2S_BCK=GPIO_NUM_6`, `HAL_PIN_I2S_WS=GPIO_NUM_4`, `HAL_PIN_I2S_DATA=GPIO_NUM_5`
  - EC11 Encoder (`HAL_HAS_ENCODER 1`): `HAL_PIN_ENC_A=GPIO_NUM_12`, `HAL_PIN_ENC_B=GPIO_NUM_13`, `HAL_PIN_ENC_SW=GPIO_NUM_14`
- **Forbidden GPIOs:** Never assign `GPIO 35, 36, 37` (Octal PSRAM), `GPIO 19, 20` (USB), or `GPIO 0, 3, 45, 46` (strapping).

## Preserved Fixes (Do Not Revert)
- `include/snapcast_protocol.h`: `SNAPCAST_WIRE_CHUNK_TS_SIZE = 12`
- `include/audio_engine.h`: `AUDIO_PREFILL_MS = 750`, `AUDIO_LOW_WATER_MS = 150` (keep as Snapclient defaults)
- `src/idf_encoder.cpp`: `GPIO_PULLUP_ENABLE` and `MALLOC_CAP_INTERNAL` stack
- `src/idf_dlna.cpp`: raised `"dlna-ssdp"` stack (`6144` or `8192`)
- `src/idf_snapclient.cpp` & `src/idf_main.cpp`: `SO_KEEPALIVE`, `shutdown(sock_, SHUT_RDWR)` before `close()`, `EAGAIN` retry tolerance, and 3-second reconnect cooldown
- `sdkconfig.amped-esp32s3-idf` & `sdkconfig.defaults`: `CONFIG_LWIP_TCP_WND_DEFAULT=32768`, `CONFIG_LWIP_TCP_RECVMBOX_SIZE=32`, `CONFIG_LWIP_TCPIP_RECVMBOX_SIZE=64`
- **Voice commands:** Keep all audio clips in `data/` and keep `geelen_idf::voiceCacheInit()` enabled.
- **FreeRTOS stack rule:** Keep task stacks in internal DRAM (`MALLOC_CAP_INTERNAL`); place large audio/jitter buffers in PSRAM (`MALLOC_CAP_SPIRAM`).