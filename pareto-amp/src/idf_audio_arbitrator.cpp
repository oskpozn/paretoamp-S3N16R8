// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Geelen Audio contributors

#include "idf_audio_arbitrator.h"

#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32

#include "audio_engine.h"
#include "idf_config_manager.h"
#include "idf_events.h"
#include "idf_state_stream.h"
#include "idf_voice_feedback.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <atomic>

namespace geelen_idf {

namespace {

constexpr const char* TAG = "arb";
constexpr uint64_t kGraceDurationUs = 8000000ULL;
constexpr uint32_t kAirplayPrefillMs = 240;
constexpr uint32_t kAirplayLowWaterMs = 40;
constexpr uint32_t kSpotifyPrefillMs = 300;
constexpr uint32_t kSpotifyLowWaterMs = 60;
// USB mode uses 8 * 128 = 1024-frame I2S DMA (~23 ms); 50 ms prefill (~2205 frames) leaves
// ~1181 frames (~27 ms) in ring after DMA prime, well above 10 ms (441-frame) low-water.
constexpr uint32_t kUsbPrefillMs = 50;
constexpr uint32_t kUsbLowWaterMs = 10;

geelen::AudioEngine* s_engine = nullptr;
ConfigManager* s_cfg = nullptr;
ArbHooks s_hooks{};
SemaphoreHandle_t s_mutex = nullptr;
esp_timer_handle_t s_grace_timer = nullptr;

std::atomic<bool> s_active{false};
std::atomic<bool> s_enabled{true};
std::atomic<ArbOwner> s_default_owner{ArbOwner::Snapclient};
std::atomic<ArbOwner> s_owner{ArbOwner::Snapclient};
std::atomic<ArbState> s_state{ArbState::Snapclient};
ArbOwner s_last_non_default = ArbOwner::Snapclient;
uint32_t s_grace_epoch = 0;

ArbState stateForOwner(ArbOwner o) {
  switch (o) {
    case ArbOwner::Snapclient: return ArbState::Snapclient;
    case ArbOwner::AirPlay:    return ArbState::AirPlay;
    case ArbOwner::DLNA:       return ArbState::DLNA;
    case ArbOwner::Spotify:    return ArbState::Spotify;
    case ArbOwner::Usb:        return ArbState::Usb;
  }
  return ArbState::Snapclient;
}

bool isDirectCast(ArbState st) {
  return st == ArbState::AirPlay || st == ArbState::DLNA || st == ArbState::Spotify;
}

void applyPrefillForOwner(ArbOwner owner) {
  if (!s_engine) return;
  if (owner == ArbOwner::AirPlay) {
    s_engine->setPrefillConfig(kAirplayPrefillMs, kAirplayLowWaterMs);
  } else if (owner == ArbOwner::Spotify) {
    s_engine->setPrefillConfig(kSpotifyPrefillMs, kSpotifyLowWaterMs);
  } else if (owner == ArbOwner::Usb) {
    s_engine->setPrefillConfig(kUsbPrefillMs, kUsbLowWaterMs);
  } else {
    s_engine->setPrefillConfig(geelen::AUDIO_PREFILL_MS, geelen::AUDIO_LOW_WATER_MS);
  }
}

void stopSessionForOwner(ArbOwner owner) {
  if (owner == ArbOwner::AirPlay && s_hooks.stop_airplay_session) {
    s_hooks.stop_airplay_session();
  } else if (owner == ArbOwner::DLNA && s_hooks.stop_dlna_playback) {
    s_hooks.stop_dlna_playback();
  } else if (owner == ArbOwner::Spotify && s_hooks.stop_spotify_session) {
    s_hooks.stop_spotify_session();
  }
}

void log_heap(const char* action) {
  const size_t dram = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  const size_t psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  ESP_LOGI(TAG, "%s (state=%s enabled=%d dram=%u B psram=%u B)",
           action, arbitrator().stateName(), (int)s_enabled.load(std::memory_order_relaxed),
           (unsigned)dram, (unsigned)psram);
}

void on_grace_timer(void*) {
  uint32_t epoch = 0;
  if (s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    epoch = s_grace_epoch;
    xSemaphoreGive(s_mutex);
  }
  eventPost(EV_ARB_GRACE_EXPIRED, &epoch, sizeof(epoch));
}

void on_grace_expired_event(void*, esp_event_base_t, int32_t, void* event_data) {
  if (!s_active.load(std::memory_order_acquire) || !s_mutex) return;
  const uint32_t evt_epoch = event_data ? *static_cast<const uint32_t*>(event_data) : 0;

  ArbOwner prev = ArbOwner::Snapclient;
  ArbOwner def = ArbOwner::Snapclient;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (s_state.load(std::memory_order_relaxed) != ArbState::GraceWait ||
      evt_epoch != s_grace_epoch) {
    xSemaphoreGive(s_mutex);
    return;
  }
  prev = s_last_non_default;
  def = s_default_owner.load(std::memory_order_relaxed);
  s_owner.store(def, std::memory_order_release);
  s_state.store(stateForOwner(def), std::memory_order_release);
  xSemaphoreGive(s_mutex);

  stopSessionForOwner(prev);

  if (s_hooks.restore_local_volume) {
    s_hooks.restore_local_volume();
  }
  if (s_engine) {
    applyPrefillForOwner(def);
    if (!voiceFeedbackActive()) s_engine->flush();
  }

  log_heap(def == ArbOwner::Usb ? "8s grace expired -> Usb" : "8s grace expired -> Snapclient");
  stateStreamMarkDirty();
}

}  // namespace

void AudioArbitrator::init(geelen::AudioEngine* engine, ConfigManager* cfg,
                           const ArbHooks& hooks, ArbOwner default_owner) {
  s_engine = engine;
  s_cfg = cfg;
  s_hooks = hooks;
  if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
  if (!s_grace_timer) {
    esp_timer_create_args_t targs{};
    targs.callback = &on_grace_timer;
    targs.name = "arb-grace";
    esp_timer_create(&targs, &s_grace_timer);
  }
  eventRegister(EV_ARB_GRACE_EXPIRED, &on_grace_expired_event, nullptr);

  const bool en = (default_owner == ArbOwner::Usb)
                      ? (cfg ? cfg->getUsbAutoSwitchEnabled() : true)
                      : (cfg ? cfg->getAutoSwitchEnabled() : true);
  s_enabled.store(en, std::memory_order_release);
  s_default_owner.store(default_owner, std::memory_order_release);
  s_owner.store(default_owner, std::memory_order_release);
  s_state.store(stateForOwner(default_owner), std::memory_order_release);
  s_last_non_default = default_owner;
  s_grace_epoch = 0;
  if (s_engine) {
    applyPrefillForOwner(default_owner);
  }
  s_active.store(true, std::memory_order_release);
  log_heap("arbitrator initialized");
}

bool AudioArbitrator::isActive() const {
  return s_active.load(std::memory_order_acquire);
}

void AudioArbitrator::setEnabled(bool en) {
  if (!s_active.load(std::memory_order_acquire) || !s_mutex) {
    s_enabled.store(en, std::memory_order_release);
    return;
  }

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const bool prev_en = s_enabled.load(std::memory_order_relaxed);
  s_enabled.store(en, std::memory_order_release);
  if (prev_en == en) {
    xSemaphoreGive(s_mutex);
    return;
  }

  const ArbOwner def = s_default_owner.load(std::memory_order_relaxed);
  bool was_dlna = false;
  bool was_spotify = false;
  bool was_airplay = false;
  if (!en) {
    s_grace_epoch++;
    if (s_grace_timer) (void)esp_timer_stop(s_grace_timer);
    const ArbState st = s_state.load(std::memory_order_relaxed);
    was_airplay = (st == ArbState::AirPlay ||
                   (st == ArbState::GraceWait && s_last_non_default == ArbOwner::AirPlay));
    was_dlna = (st == ArbState::DLNA ||
                (st == ArbState::GraceWait && s_last_non_default == ArbOwner::DLNA));
    was_spotify = (st == ArbState::Spotify ||
                   (st == ArbState::GraceWait && s_last_non_default == ArbOwner::Spotify));
    s_owner.store(def, std::memory_order_release);
    s_state.store(stateForOwner(def), std::memory_order_release);
  }
  xSemaphoreGive(s_mutex);

  if (!en) {
    if (s_hooks.set_airplay_enabled) s_hooks.set_airplay_enabled(false);
    if (s_hooks.set_spotify_enabled) s_hooks.set_spotify_enabled(false);
    if (was_airplay && s_hooks.stop_airplay_session) s_hooks.stop_airplay_session();
    if (was_dlna && s_hooks.stop_dlna_playback) s_hooks.stop_dlna_playback();
    if (was_spotify && s_hooks.stop_spotify_session) s_hooks.stop_spotify_session();
    if (s_hooks.restore_local_volume) s_hooks.restore_local_volume();
    if (s_engine) {
      applyPrefillForOwner(def);
      if (!voiceFeedbackActive()) s_engine->flush();
    }
    log_heap(def == ArbOwner::Usb ? "auto-switch DISABLED -> Usb"
                                  : "auto-switch DISABLED -> Snapclient");
  } else {
    if (s_hooks.set_airplay_enabled) s_hooks.set_airplay_enabled(true);
    if (s_hooks.set_spotify_enabled) s_hooks.set_spotify_enabled(true);
    log_heap("auto-switch ENABLED");
  }

  stateStreamMarkDirty();
}

bool AudioArbitrator::isEnabled() const {
  return s_enabled.load(std::memory_order_acquire);
}

bool AudioArbitrator::requestOwnership(ArbOwner requester) {
  if (!s_active.load(std::memory_order_acquire) || !s_mutex) return true;
  const ArbOwner def = s_default_owner.load(std::memory_order_acquire);
  if (requester != def && !s_enabled.load(std::memory_order_acquire)) {
    ESP_LOGW(TAG, "takeover rejected (auto-switch disabled, requester=%u)", (unsigned)requester);
    return false;
  }

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (requester != def && !s_enabled.load(std::memory_order_relaxed)) {
    xSemaphoreGive(s_mutex);
    return false;
  }

  const ArbState prev_state = s_state.load(std::memory_order_relaxed);
  const ArbState req_state = stateForOwner(requester);
  if (prev_state == req_state) {
    s_grace_epoch++;
    if (s_grace_timer) (void)esp_timer_stop(s_grace_timer);
    xSemaphoreGive(s_mutex);
    return true;
  }

  // Direct casts (AirPlay/DLNA/Spotify) have priority over Snapclient when USB is default.
  if (def == ArbOwner::Usb && requester == ArbOwner::Snapclient && isDirectCast(prev_state)) {
    xSemaphoreGive(s_mutex);
    return false;
  }

  s_grace_epoch++;
  if (s_grace_timer) (void)esp_timer_stop(s_grace_timer);

  const bool leaving_snap = (prev_state == ArbState::Snapclient);
  const bool stop_snap = leaving_snap && (def == ArbOwner::Snapclient) && (requester != ArbOwner::Snapclient);
  const bool stop_airplay =
      (requester != ArbOwner::AirPlay &&
       (prev_state == ArbState::AirPlay ||
        (prev_state == ArbState::GraceWait && s_last_non_default == ArbOwner::AirPlay)));
  const bool stop_dlna =
      (requester != ArbOwner::DLNA &&
       (prev_state == ArbState::DLNA ||
        (prev_state == ArbState::GraceWait && s_last_non_default == ArbOwner::DLNA)));
  const bool stop_spotify =
      (requester != ArbOwner::Spotify &&
       (prev_state == ArbState::Spotify ||
        (prev_state == ArbState::GraceWait && s_last_non_default == ArbOwner::Spotify)));

  s_owner.store(requester, std::memory_order_release);
  s_state.store(req_state, std::memory_order_release);
  if (requester != def) {
    s_last_non_default = requester;
  }
  xSemaphoreGive(s_mutex);

  if (stop_snap && s_hooks.stop_snapclient) s_hooks.stop_snapclient();
  if (stop_airplay && s_hooks.stop_airplay_session) s_hooks.stop_airplay_session();
  if (stop_dlna && s_hooks.stop_dlna_playback) s_hooks.stop_dlna_playback();
  if (stop_spotify && s_hooks.stop_spotify_session) s_hooks.stop_spotify_session();
  if (leaving_snap && requester != ArbOwner::Snapclient && s_hooks.restore_local_volume) {
    s_hooks.restore_local_volume();
  }

  if (s_engine) {
    if (!voiceFeedbackActive()) s_engine->flush();
    applyPrefillForOwner(requester);
  }

  log_heap(requester == ArbOwner::AirPlay   ? "takeover -> AirPlay"
           : requester == ArbOwner::DLNA    ? "takeover -> DLNA"
           : requester == ArbOwner::Spotify ? "takeover -> Spotify"
           : requester == ArbOwner::Usb     ? "takeover -> Usb"
                                            : "takeover -> Snapclient");
  stateStreamMarkDirty();
  return true;
}

void AudioArbitrator::releaseOwnership(ArbOwner releaser) {
  if (!s_active.load(std::memory_order_acquire) || !s_mutex) return;
  const ArbOwner def = s_default_owner.load(std::memory_order_acquire);
  if (releaser == def) return;

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (s_state.load(std::memory_order_relaxed) != stateForOwner(releaser)) {
    xSemaphoreGive(s_mutex);
    return;
  }

  // When USB is default, Snapclient already waited on its own silence timeout,
  // so return straight to USB instead of adding another 8s silent wait.
  if (def == ArbOwner::Usb && releaser == ArbOwner::Snapclient) {
    s_grace_epoch++;
    if (s_grace_timer) (void)esp_timer_stop(s_grace_timer);
    s_owner.store(def, std::memory_order_release);
    s_state.store(ArbState::Usb, std::memory_order_release);
    xSemaphoreGive(s_mutex);

    if (s_hooks.restore_local_volume) s_hooks.restore_local_volume();
    if (s_engine) {
      applyPrefillForOwner(def);
      if (!voiceFeedbackActive()) s_engine->flush();
    }
    log_heap("Snapclient idle -> Usb");
    stateStreamMarkDirty();
    return;
  }

  s_last_non_default = releaser;
  s_state.store(ArbState::GraceWait, std::memory_order_release);
  s_grace_epoch++;
  if (s_grace_timer) {
    (void)esp_timer_stop(s_grace_timer);
    esp_timer_start_once(s_grace_timer, kGraceDurationUs);
  }
  xSemaphoreGive(s_mutex);

  if (s_engine && !voiceFeedbackActive()) s_engine->flush();
  log_heap(releaser == ArbOwner::AirPlay   ? "AirPlay stopped -> GraceWait (8s)"
           : releaser == ArbOwner::Spotify ? "Spotify stopped -> GraceWait (8s)"
                                           : "DLNA stopped -> GraceWait (8s)");
  stateStreamMarkDirty();
}

bool AudioArbitrator::canFeed(ArbOwner caller) const {
  if (!s_active.load(std::memory_order_acquire)) return true;
  return s_state.load(std::memory_order_acquire) == stateForOwner(caller);
}

bool AudioArbitrator::isSnapclientPaused() const {
  if (!s_active.load(std::memory_order_acquire)) return false;
  if (s_default_owner.load(std::memory_order_acquire) == ArbOwner::Usb) {
    return false;  // Keep Snapclient TCP connected at all times in USB + Auto-Switch.
  }
  return s_state.load(std::memory_order_acquire) != ArbState::Snapclient;
}

ArbOwner AudioArbitrator::defaultOwner() const {
  return s_default_owner.load(std::memory_order_acquire);
}

ArbOwner AudioArbitrator::currentOwner() const {
  return s_owner.load(std::memory_order_acquire);
}

ArbState AudioArbitrator::currentState() const {
  return s_state.load(std::memory_order_acquire);
}

const char* AudioArbitrator::stateName() const {
  switch (s_state.load(std::memory_order_acquire)) {
    case ArbState::Snapclient: return "snapclient";
    case ArbState::AirPlay:    return "airplay";
    case ArbState::DLNA:       return "dlna";
    case ArbState::Spotify:    return "spotify";
    case ArbState::GraceWait:  return "grace";
    case ArbState::Usb:        return "usb";
  }
  return "snapclient";
}

AudioArbitrator& arbitrator() {
  static AudioArbitrator s_inst;
  return s_inst;
}

}  // namespace geelen_idf

#endif
