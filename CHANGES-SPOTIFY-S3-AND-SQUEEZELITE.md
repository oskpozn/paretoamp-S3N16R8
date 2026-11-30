# Pareto Amp (ESP32-S3-N16R8) — Spotify Connect (`cspot`), Auto-Switch & `sle118/squeezelite-esp32` Integration Notes

This document records all firmware, component, configuration, and Web UI changes integrated for the **ESP32-S3-N16R8 (16 MB Flash / 8 MB Octal PSRAM)** target (`amped-esp32s3-idf`) in `pareto-amp/`, alongside the Phase 1 changes documented in `CHANGES-AUTOSWITCH-DLNA-AIRPLAY.md`.

---

## 1. Components & Solutions Adapted from `sle118/squeezelite-esp32`

### A. AirPlay 1 (RAOP) — `pareto-amp/components/raop/`
- Vendored `components/raop/` (`raop.c`, `rtp.c`, `util.c`, `dmap_parser.c`, and open-source ALAC decoder `components/raop/alac/`) adapted from `sle118/squeezelite-esp32`.
- Updated for **ESP-IDF 5.5.2** and **mbedTLS 3.x** (`EndianPortable.c` Xtensa little-endian support, clean `RAOP_STOP` emission when the RTSP socket closes unexpectedly while `ctx->rtp != NULL`).
- Kept task stacks (`raop-rtsp`, `raop-rtp`, `raop-dacp`) in internal DRAM on ESP32-S3 (`MALLOC_CAP_INTERNAL`) per workspace memory rules, while placing the RTP reorder buffer (`s_rtp_backing`) and PCM staging ring (`s_stage`) in Octal PSRAM (`MALLOC_CAP_SPIRAM`).

### B. Spotify Connect (`cspot` + `bell`) — `pareto-amp/components/spotify/`
- **Decoupled from `squeezelite-esp32` core:**
  - Imported `cspot`, `bell`, `nanopb`, and `bell`'s bundled `tremor` Vorbis decoder into `pareto-amp/components/spotify/cspot/`.
  - Removed squeezelite-coupled `cspot_sink.c` and `linker.lf`, and omitted squeezelite core dependencies (`slimproto`, `displayer`, `platform_config`, `tools`, `output_vis`, `messaging`).
  - Replaced squeezelite hooks with a clean C/C++ interface ([cspot_sink.h](pareto-amp/components/spotify/cspot_sink.h), [cspot_private.h](pareto-amp/components/spotify/cspot_private.h)) and standalone adapter [Shim.cpp](pareto-amp/components/spotify/Shim.cpp) (`cspot_create`, `cspot_cmd`, `cspot_set_enabled`, `cspot_set_mdns_enabled`, `cspot_stop_session`, `cspot_set_device_name`, `cspot_handle_http_get`, `cspot_handle_http_post`).
- **Component build isolation (`pareto-amp/components/spotify/CMakeLists.txt` & `cspot/CMakeLists.txt`):**
  - Pre-generated `nanopb` protobuf C sources (`cspot/protobuf/*.pb.{c,h}`) so Windows builds do not depend on runtime `protoc` invocation.
  - Enabled minimal `bell` build flags: `BELL_DISABLE_CODECS=ON`, `BELL_DISABLE_SINKS=ON`, `BELL_DISABLE_FMT=ON`, `BELL_DISABLE_REGEX=ON`, `BELL_ONLY_CJSON=ON`, `BELL_DISABLE_MQTT=ON`, `BELL_DISABLE_WEBSERVER=ON`, `CSPOT_TARGET_ESP32=ON`, `BELL_EXTERNAL_VORBIS=""` (bundled `tremor`), and `BELL_EXTERNAL_CJSON="idf::json"`.
  - Scoped `cxx_std_20`, `PB_ENABLE_MALLOC`, `PB_FIELD_32BIT`, and compiler warning suppressions to `spotify` / `cspot` without altering global project C++ flags.
- **Zeroconf / mDNS & NVS integration (`Shim.cpp`):**
  - Coexists on HTTP port `80` by exposing `GET /spotify_info` and `POST /spotify_info` through Pareto Amp's existing `esp_http_server` instance (registered before the `/*` static catch-all), advertising `_spotify-connect._tcp` via ESP-IDF `mdns`, and persisting optional reusable credentials in NVS (`spotify` / `credentials`).

---

## 2. Critical Bug Fixes in `cspot` / `bell`

1. **`login5` Token Flow (`cspot/src/AccessKeyFetcher.cpp`):**
   - Replaced legacy token resolution with Spotify `https://login5.spotify.com/v3/login` protobuf requests using `LoginRequest_stored_credential_tag` (`LOGIN5_CLIENT_ID = "65b708073fc0480ea92a077233ca87bd"`), extracting `access_token` and half-TTL expiration with retry backoff.
2. **Safe JSON Parsing (`cspot/src/TrackQueue.cpp`):**
   - Added null/array/string bounds checks when reading `"cdnurl"` via `cJSON` under `BELL_ONLY_CJSON` so missing/error responses fail the queued track gracefully instead of dereferencing null pointers.
3. **`Bell::Task` Allocation Guard (`cspot/bell/main/utilities/include/BellTask.h`):**
   - Checked both `xStack` (`MALLOC_CAP_SPIRAM`) and `xTaskBuffer` (`MALLOC_CAP_INTERNAL`) before calling `xTaskCreateStaticPinnedToCore`, cleanly freeing and returning `false` if allocation fails.
4. **Session Task Stack Headroom (`cspot/src/MercurySession.cpp`):**
   - Raised `mercury_dispatcher` stack size from `4 * 1024` to `8 * 1024` bytes to eliminate stack exhaustion during TLS/key/Mercury callbacks.

---

## 3. Pareto Amp Firmware, Arbitrator, API & Web UI Changes

- **Spotify Bridge (`pareto-amp/src/idf_spotify.h`, `pareto-amp/src/idf_spotify.cpp`, `pareto-amp/src/CMakeLists.txt`):**
  - Defined `HAL_HAS_SPOTIFY 1` (`CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32`), feeding 44.1 kHz 16-bit stereo PCM into `AudioEngine` (`kSpotifyPrefillMs = 300`, `kSpotifyLowWaterMs = 60`, high-water `1000 ms`).
  - Wired `CSPOT_BUSY`, `CSPOT_START`, `CSPOT_PLAY`, `CSPOT_PAUSE`, `CSPOT_STOP`, `CSPOT_DISC`, `CSPOT_FLUSH`, `CSPOT_SEEK`, `CSPOT_VOLUME`, `CSPOT_TRACK_INFO`, `CSPOT_QUERY_STARTED`, and `CSPOT_QUERY_REMAINING`.
  - Fixed volume scaling (`0..65535` → `0..100%`) onto both `AudioEngine` (`setVolume` / `setMuted`) and hardware DAC volume (`dacHasHwVolume()` / `dacSetVolume()`).
- **Audio Arbitrator (`pareto-amp/src/idf_audio_arbitrator.h`, `pareto-amp/src/idf_audio_arbitrator.cpp`):**
  - Added `ArbOwner::Spotify` / `ArbState::Spotify` (`3`) alongside `Snapclient`, `AirPlay`, `DLNA`, and `GraceWait` (`8 s` hold before restoring Snapclient `AUDIO_PREFILL_MS = 750`, `AUDIO_LOW_WATER_MS = 150`), plus `stop_spotify_session` and `set_spotify_enabled` hooks.
- **Mode Enum, HTTP Server, Identity, Voice & Tests:**
  - Added `AudioSource::Spotify = 6` (`"spotify"`) across `idf_config_manager.h`, `idf_config_manager.cpp`, `idf_mode_manager.h`, `idf_api.cpp` (`"supports_spotify"` + mode validation), `idf_identity.cpp`, `idf_voice_feedback.cpp`, `idf_main.cpp`, and `test/test_native/test_native.cpp`.
  - Registered `spotifyRegisterHttpHandlers(h)` (`GET`/`POST /spotify_info`) before `/*` in `idf_http_server.cpp`.
- **Web UI (`pareto-amp/web/icons.js`, `pareto-amp/web/pages/mode.js`, `pareto-amp/web/pages/overview.js`):**
  - Added standalone `Spotify Connect` mode card, Spotify icon, live Auto-Switch description (`Snapcast / AirPlay 1 / DLNA / Spotify`), and `Spotify Connect` active-owner status badge.

---

## 4. ESP32-S3 Configuration & Preserved Invariants

- **`pareto-amp/partitions_s3_16mb.csv` & `pareto-amp/platformio.ini`:**
  - `16 MB` Flash layout (`4 MiB` `ota_0`, `4 MiB` `ota_1`, `3 MiB` `spiffs`), `default_envs = amped-esp32s3-idf`.
- **`pareto-amp/sdkconfig.amped-esp32s3-idf` & `pareto-amp/sdkconfig.defaults`:**
  - Enabled `CONFIG_SPIRAM_MODE_OCT=y`, `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` (`-Os` Windows GCC ICE workaround), `CONFIG_COMPILER_CXX_EXCEPTIONS=y`, `CONFIG_LWIP_MAX_SOCKETS=28`, `CONFIG_MDNS_MAX_SERVICES=6`, `CONFIG_LWIP_TCP_WND_DEFAULT=32768`, `CONFIG_LWIP_TCP_RECVMBOX_SIZE=32`, and `CONFIG_LWIP_TCPIP_RECVMBOX_SIZE=64`.
- **Preserved hardware & protocol fixes (`AGENTS.md`):**
  - Kept `SNAPCAST_WIRE_CHUNK_TS_SIZE = 12`, `AUDIO_PREFILL_MS = 750`, `AUDIO_LOW_WATER_MS = 150`, EC11 encoder `GPIO_PULLUP_ENABLE` + `MALLOC_CAP_INTERNAL` stack, `SO_KEEPALIVE` + `shutdown(..., SHUT_RDWR)` + 3-second Snapclient reconnect cooldown, and all 8 `data/audio/*.mp3` voice clips with `voiceCacheInit()`.

---

## 5. Verified S3 Output

- Flashed and hardware-verified on ESP32-S3-N16R8 (`COM6` and `COM5`), including Auto-Switch playback across Snapclient, AirPlay 1, DLNA, and Spotify Connect with working volume control.
- Exported merged 16 MB standalone factory image (offset `0x0`): `dist/S3-Autoswitch-DLNA-Airplay-spotify.bin` (`11,665,408` bytes; excluded from git by `.gitignore`).
