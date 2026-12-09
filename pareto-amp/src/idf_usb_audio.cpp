// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Geelen Audio contributors
//
// USB Audio Class playback producer. Host PCM → StreamBuffer → usb_pump
// (Core 1 prio 12) → resample to 44.1 kHz → AudioEngine::feedPCM.
//
// UAC is implemented with espressif/usb_device_uac (TinyUSB). esp_tinyusb
// does not expose the AUDIO class; mixing it with usb_device_uac is
// unsupported. Console in USB mode stays on UART; flash via ROM download
// (hold BOOT) or UART. Other S3 modes keep USB-Serial-JTAG.

#include "idf_usb_audio.h"

#if HAL_HAS_USB_AUDIO

#include "audio_engine.h"
#include "idf_audio_arbitrator.h"
#include "idf_config_manager.h"
#include "idf_events.h"
#include "idf_identity.h"
#include "idf_voice_feedback.h"

#include "usb_device_uac.h"

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "driver/usb_serial_jtag.h"
#include "soc/soc.h"
#ifdef CONFIG_SOC_USB_SERIAL_JTAG_SUPPORTED
#include "soc/usb_serial_jtag_reg.h"
#endif

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"
#include "freertos/idf_additions.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace geelen_idf {

namespace {

constexpr const char* TAG = "usb-audio";

#ifndef CONFIG_UAC_SAMPLE_RATE
#define CONFIG_UAC_SAMPLE_RATE 48000
#endif

constexpr size_t kPcmSbBytes = 24 * 1024;
constexpr uint32_t kHostRateHz = (uint32_t)CONFIG_UAC_SAMPLE_RATE;
constexpr uint32_t kIdleStopUs = 250000;

geelen::AudioEngine* s_engine = nullptr;
ConfigManager* s_cfg = nullptr;
StreamBufferHandle_t s_pcm_sb = nullptr;
StaticStreamBuffer_t s_pcm_sb_struct{};
uint8_t* s_pcm_sb_storage = nullptr;

// Kept off pumpTask's stack so the task fits comfortably inside 4096 B DRAM.
uint8_t s_pump_rx[1024];
int16_t s_resample_win[(256 + 1) * 2];
int16_t s_resample_out[280 * 2];
uint8_t s_dump_buf[256];

std::atomic<bool> s_up{false};
std::atomic<bool> s_streaming{false};
std::atomic<bool> s_streaming_evt_pending{false};
std::atomic<uint64_t> s_last_pcm_us{0};
std::atomic<bool> s_pcm_flush{false};
std::atomic<uint32_t> s_sb_drops{0};

uint32_t s_pos_q16 = 0;
int16_t s_carry_frame[2] = {0, 0};
bool s_have_carry = false;
uint32_t s_step_adj_q16 = (1u << 16);

extern "C" void on_volume_changed() __attribute__((weak));

void releaseUsbSerialJtag() {
#ifdef CONFIG_SOC_USB_SERIAL_JTAG_SUPPORTED
  (void)usb_serial_jtag_driver_uninstall();
#if defined(USB_SERIAL_JTAG_CONF0_REG) && defined(USB_SERIAL_JTAG_USB_PAD_ENABLE)
  CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
#endif
  ESP_LOGI(TAG, "released USB-Serial-JTAG pad for TinyUSB OTG");
#endif
}

esp_err_t uacOutputCb(uint8_t* buf, size_t len, void* /*ctx*/) {
  if (!buf || len == 0 || !s_pcm_sb) return ESP_OK;

  s_last_pcm_us.store((uint64_t)esp_timer_get_time(), std::memory_order_relaxed);
  bool was = s_streaming.exchange(true, std::memory_order_relaxed);
  if (!was) s_streaming_evt_pending.store(true, std::memory_order_release);

  if (voiceFeedbackActive() ||
      (arbitrator().isActive() && !arbitrator().canFeed(ArbOwner::Usb))) {
    return ESP_OK;
  }

  const size_t want = len & ~(size_t)3;
  if (want == 0) return ESP_OK;

  if (xPortInIsrContext()) {
    BaseType_t hpw = pdFALSE;
    size_t sent = xStreamBufferSendFromISR(s_pcm_sb, buf, want, &hpw);
    if (sent < want) s_sb_drops.fetch_add(1, std::memory_order_relaxed);
    if (hpw == pdTRUE) portYIELD_FROM_ISR();
  } else {
    const size_t space = xStreamBufferSpacesAvailable(s_pcm_sb) & ~(size_t)3;
    const size_t n = want < space ? want : space;
    if (n > 0) {
      (void)xStreamBufferSend(s_pcm_sb, buf, n, 0);
    }
    if (n < want) s_sb_drops.fetch_add(1, std::memory_order_relaxed);
  }
  return ESP_OK;
}

void uacMuteCb(uint32_t mute, void* /*ctx*/) {
  if (!s_cfg) return;
  if (arbitrator().isActive() && !arbitrator().canFeed(ArbOwner::Usb)) return;
  s_cfg->setMuted(mute != 0);
  if (&on_volume_changed) on_volume_changed();
}

void uacVolumeCb(uint32_t volume, void* /*ctx*/) {
  if (!s_cfg) return;
  if (arbitrator().isActive() && !arbitrator().canFeed(ArbOwner::Usb)) return;
  // usb_device_uac maps Feature Unit dB to ~0–100. Values above 100 are
  // either a host overshoot or a negative-dB int truncated to uint32_t.
  uint8_t pct = 100;
  if (volume <= 100) pct = (uint8_t)volume;
  else if (volume > 200) pct = 0;
  s_cfg->setVolumeLR(pct, pct);
  if (&on_volume_changed) on_volume_changed();
}

void resetResample() {
  s_pos_q16 = 0;
  s_have_carry = false;
  s_step_adj_q16 = (1u << 16);
}

void drainSb() {
  if (!s_pcm_sb) return;
  while (xStreamBufferBytesAvailable(s_pcm_sb) > 0) {
    (void)xStreamBufferReceive(s_pcm_sb, s_dump_buf, sizeof(s_dump_buf), 0);
  }
}

void resampleAndFeed(const uint8_t* data, uint32_t len) {
  if (!s_engine || !data || len < 4) return;
  if (voiceFeedbackActive()) return;
  if (arbitrator().isActive() && !arbitrator().canFeed(ArbOwner::Usb)) return;

  const int16_t* in = reinterpret_cast<const int16_t*>(data);
  const size_t in_frames = (len / sizeof(int16_t)) / 2;
  if (in_frames < 1) return;

  const size_t fill = s_engine->bufferedFrames();
  // Target ~10 ms steady-state ring fill above 11.6 ms I2S DMA (~21.6 ms total USB latency)
  // while keeping 2x margin above the 5 ms (220-frame) low-water threshold.
  constexpr size_t kUsbTargetFrames = 440;
  const int32_t err = s_engine->isOutputActive()
                          ? ((int32_t)fill - (int32_t)kUsbTargetFrames)
                          : 0;

  // Pace USB host clock smoothly via async feedback EP (-2000..+2000 ppm).
  int32_t fb_ppm = -(err * 1500) / 1024;
  if (fb_ppm > 2000) fb_ppm = 2000;
  if (fb_ppm < -2000) fb_ppm = -2000;
  uac_device_set_feedback_ppm(fb_ppm);

  // Direct 1:1 passthrough when host matches 44.1 kHz and fill is within +-1800 frames (~40ms).
  // Fall back to gentle software drift correction only if host ignores async feedback.
  if (kHostRateHz == (uint32_t)geelen::SAMPLE_RATE && err >= -1800 && err <= 1800 && !s_have_carry) {
    s_pos_q16 = 0;
    s_step_adj_q16 = (1u << 16);
    s_engine->feedPCM(data, in_frames * 4);
    return;
  }

  // Keep software drift slope gentle (±2000 ppm) so pitch remains imperceptible while fb_ppm tracks clock.
  int32_t ppm = (err * 2000) / 8192;
  if (ppm > 2000) ppm = 2000;
  if (ppm < -2000) ppm = -2000;
  s_step_adj_q16 = (uint32_t)((1 << 16) + (int32_t)((int64_t)ppm * (1 << 16) / 1000000LL));

  size_t w_frames = 0;
  size_t consumed = 0;
  while (consumed < in_frames) {
    w_frames = 0;
    if (s_have_carry) {
      s_resample_win[0] = s_carry_frame[0];
      s_resample_win[1] = s_carry_frame[1];
      w_frames = 1;
    }
    const size_t room = 256 - w_frames;
    const size_t take = (in_frames - consumed) < room ? (in_frames - consumed) : room;
    memcpy(s_resample_win + w_frames * 2, in + consumed * 2, take * 2 * sizeof(int16_t));
    w_frames += take;
    consumed += take;
    if (w_frames < 2) {
      s_carry_frame[0] = s_resample_win[0];
      s_carry_frame[1] = s_resample_win[1];
      s_have_carry = true;
      return;
    }

    const uint32_t base_step =
        (uint32_t)(((uint64_t)kHostRateHz << 16) / (uint64_t)geelen::SAMPLE_RATE);
    const uint32_t step = (uint32_t)(((uint64_t)base_step * (uint64_t)s_step_adj_q16) >> 16);
    const uint32_t end_q16 = (uint32_t)((w_frames - 1) << 16);

    size_t out_frames = 0;
    while (s_pos_q16 < end_q16 && out_frames < 280) {
      const uint32_t idx = s_pos_q16 >> 16;
      const uint32_t frac = s_pos_q16 & 0xFFFF;
      const uint32_t inv = 0x10000 - frac;
      const int16_t* f0 = &s_resample_win[idx * 2];
      const int16_t* f1 = &s_resample_win[(idx + 1) * 2];
      for (int ch = 0; ch < 2; ch++) {
        int32_t v = (int32_t)((f0[ch] * (int32_t)inv + f1[ch] * (int32_t)frac) >> 16);
        s_resample_out[out_frames * 2 + ch] = (int16_t)v;
      }
      ++out_frames;
      s_pos_q16 += step;
    }

    s_carry_frame[0] = s_resample_win[(w_frames - 1) * 2];
    s_carry_frame[1] = s_resample_win[(w_frames - 1) * 2 + 1];
    s_have_carry = true;
    if (s_pos_q16 >= end_q16) s_pos_q16 -= end_q16;

    if (out_frames > 0) {
      s_engine->feedPCM(reinterpret_cast<const uint8_t*>(s_resample_out),
                        out_frames * 2 * sizeof(int16_t));
    }
  }
}

void pumpTask(void* /*arg*/) {
  size_t prefix = 0;
  ESP_LOGI(TAG, "usb_pump up (core 0, prio 10, host %u Hz -> %u Hz)",
           (unsigned)kHostRateHz, (unsigned)geelen::SAMPLE_RATE);
  for (;;) {
    if (s_streaming_evt_pending.exchange(false, std::memory_order_acquire)) {
      eventPost(EV_USB_STREAMING, nullptr, 0);
    }

    if (arbitrator().isActive() && !arbitrator().canFeed(ArbOwner::Usb)) {
      drainSb();
      prefix = 0;
      resetResample();
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }

    if (s_pcm_flush.exchange(false, std::memory_order_relaxed)) {
      drainSb();
      prefix = 0;
      resetResample();
    }

    const uint64_t now = (uint64_t)esp_timer_get_time();
    const uint64_t last = s_last_pcm_us.load(std::memory_order_relaxed);
    if (s_streaming.load(std::memory_order_relaxed) && last != 0 &&
        (now - last) > kIdleStopUs) {
      if (s_streaming.exchange(false, std::memory_order_relaxed)) {
        eventPost(EV_USB_STOPPED, nullptr, 0);
        s_pcm_flush.store(true, std::memory_order_relaxed);
      }
    }

    const size_t n = xStreamBufferReceive(s_pcm_sb, s_pump_rx + prefix, sizeof(s_pump_rx) - prefix,
                                          pdMS_TO_TICKS(20));
    const uint32_t drops = s_sb_drops.exchange(0, std::memory_order_relaxed);
    if (drops > 0) {
      ESP_LOGW(TAG, "pcm StreamBuffer overflow drops=%lu", (unsigned long)drops);
    }
    const size_t total = prefix + n;
    const size_t aligned = total & ~(size_t)3;
    if (aligned >= 4) {
      resampleAndFeed(s_pump_rx, (uint32_t)aligned);
    }
    prefix = total - aligned;
    if (prefix > 0 && aligned > 0) memmove(s_pump_rx, s_pump_rx + aligned, prefix);
  }
}

}  // namespace

bool usbAudioBegin(geelen::AudioEngine* engine, ConfigManager* cfg, const char* device_name) {
  if (s_up.load(std::memory_order_relaxed)) return true;
  if (!engine) return false;
  s_engine = engine;
  s_cfg = cfg;
  const char* prod_name = (device_name && device_name[0]) ? device_name : kDefaultDeviceName;
  char host[HOSTNAME_MAX] = {0};
  if (s_cfg) s_cfg->getHostname(host, sizeof(host));
  if (!host[0] && !identityCopyHostname(host, sizeof(host))) {
    snprintf(host, sizeof(host), "%s", kFallbackHost);
  }
  uint8_t mac[6] = {0};
  (void)esp_read_mac(mac, ESP_MAC_WIFI_STA);
  // Derive USB iSerialNumber deterministically from board MAC + configured hostname + friendly name
  // so Windows re-reads iProduct when renamed while keeping the same endpoint across reboots.
  uint64_t fnv = 14695981039346656037ULL;
  auto hash_bytes = [&](const void* ptr, size_t n) {
    const uint8_t* p = (const uint8_t*)ptr;
    for (size_t i = 0; i < n; ++i) {
      fnv ^= p[i];
      fnv *= 1099511628211ULL;
    }
  };
  hash_bytes(mac, sizeof(mac));
  hash_bytes("|", 1);
  hash_bytes(host, strlen(host));
  hash_bytes("|", 1);
  hash_bytes(prod_name, strlen(prod_name));
  char serial_hex[20] = {0};
  snprintf(serial_hex, sizeof(serial_hex), "%016llX", (unsigned long long)fnv);
  uac_device_set_identity(prod_name, serial_hex);

  releaseUsbSerialJtag();

  if (!s_pcm_sb) {
    if (!s_pcm_sb_storage) {
      s_pcm_sb_storage = (uint8_t*)heap_caps_malloc(kPcmSbBytes, MALLOC_CAP_SPIRAM);
    }
    if (!s_pcm_sb_storage) {
      ESP_LOGE(TAG, "StreamBuffer storage alloc failed");
      return false;
    }
    s_pcm_sb = xStreamBufferCreateStatic(kPcmSbBytes, 192, s_pcm_sb_storage, &s_pcm_sb_struct);
    if (!s_pcm_sb) {
      ESP_LOGE(TAG, "StreamBuffer create failed");
      return false;
    }
  }

  // USB mode uses 4 * 128 = 512-frame DMA (~11.6 ms); 22 ms prefill / 5 ms low-water keeps ~21.6 ms latency.
  s_engine->setPrefillConfig(22, 5);

  if (xTaskCreatePinnedToCore(pumpTask, "usb_pump", 4096, nullptr, 10, nullptr, 0) != pdPASS) {
    ESP_LOGE(TAG, "usb_pump task create failed");
    return false;
  }

  uac_device_config_t uac_cfg = {};
  uac_cfg.skip_tinyusb_init = false;
  uac_cfg.output_cb = uacOutputCb;
  uac_cfg.input_cb = nullptr;
  uac_cfg.set_mute_cb = uacMuteCb;
  uac_cfg.set_volume_cb = uacVolumeCb;
  uac_cfg.cb_ctx = nullptr;

  esp_err_t err = uac_device_init(&uac_cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "uac_device_init failed: %s", esp_err_to_name(err));
    return false;
  }

  s_up.store(true, std::memory_order_relaxed);
  eventPost(EV_USB_MOUNTED, nullptr, 0);
  ESP_LOGI(TAG, "UAC speaker up (%u Hz 16-bit stereo, identity '%s', serial '%s')",
           (unsigned)kHostRateHz, prod_name, serial_hex);
  return true;
}

bool usbAudioMounted() { return s_up.load(std::memory_order_relaxed); }
bool usbAudioStreaming() { return s_streaming.load(std::memory_order_relaxed); }
uint32_t usbAudioHostRateHz() { return kHostRateHz; }

}  // namespace geelen_idf

#endif  // HAL_HAS_USB_AUDIO
