// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Geelen Audio contributors

#include "hal/led.h"

#include "esp_log.h"

#if HAL_HAS_WS2812

#include "led_strip.h"
#include "driver/gpio.h"
#include "sdkconfig.h"

namespace geelen_hal {

static const char* TAG = "LED/ws2812";
static led_strip_handle_t s_strip = nullptr;
#if defined(HAL_HAS_WS2812_EXT) && HAL_HAS_WS2812_EXT
static led_strip_handle_t s_ext_strip = nullptr;
#endif

// ESP32 RMT SRAM is 8 blocks × 64 symbols = 512. A WS2812 bit is two
// symbols, so 64 symbols is ~1.3 pixels of waveform — the encoder ISR must
// refill every ~40 µs. BT Classic on Core 0 stalls that ISR (cache off);
// a >50 µs gap is a mid-strip RESET (wrong colours, Core 0 retry storm).
// 512 is the hardware cap: ~10 pixels of slack. Longer strips still
// ping-pong (50 LEDs need ~2400 symbols). Do not scale past 512.
// ESP32-S3 has 4 TX blocks × 48 symbols = 192 total; split 48 (1-px onboard,
// zero ISR refill) + 144 (external 8-px stick) when HAL_HAS_WS2812_EXT=1.
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S2
static constexpr size_t kRmtMemSymbols = 512;
#elif defined(HAL_HAS_WS2812_EXT) && HAL_HAS_WS2812_EXT
static constexpr size_t kRmtMemSymbols = 48;
static constexpr size_t kRmtExtMemSymbols = 144;
#else
static constexpr size_t kRmtMemSymbols = 192;
#endif

bool ledPresent() { return true; }
uint16_t ledPixelCount() { return (uint16_t)HAL_WS2812_COUNT; }

bool ledInit() {
  if (s_strip) return true;
  gpio_reset_pin(HAL_PIN_WS2812);

  led_color_component_format_t fmt{};
  fmt.format.r_pos = 1;
  fmt.format.g_pos = 0;
  fmt.format.b_pos = 2;
  fmt.format.w_pos = 3;
  fmt.format.bytes_per_color = 1;
  fmt.format.num_components = 3;
  led_strip_config_t strip_config = {};
  strip_config.strip_gpio_num = HAL_PIN_WS2812;
  strip_config.max_leds = HAL_WS2812_COUNT;
  strip_config.led_model = LED_MODEL_WS2812;
  strip_config.color_component_format = fmt;
  led_strip_rmt_config_t rmt_config = {
      .clk_src = RMT_CLK_SRC_DEFAULT,
      .resolution_hz = 10 * 1000 * 1000,
      .mem_block_symbols = kRmtMemSymbols,
      .flags = {.with_dma = false},
  };
  esp_err_t err = led_strip_new_rmt_device(&strip_config, &rmt_config, &s_strip);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "led_strip_new_rmt_device failed: %s", esp_err_to_name(err));
    s_strip = nullptr;
    return false;
  }
  led_strip_clear(s_strip);
  ESP_LOGI(TAG, "WS2812 GPIO %d, count %u, max_duty=%u%%, rmt_mem=%u",
           (int)HAL_PIN_WS2812, (unsigned)HAL_WS2812_COUNT,
           (unsigned)HAL_WS2812_MAX_DUTY, (unsigned)kRmtMemSymbols);

#if defined(HAL_HAS_WS2812_EXT) && HAL_HAS_WS2812_EXT
  gpio_reset_pin(HAL_PIN_WS2812_EXT);
  led_strip_config_t ext_cfg = {};
  ext_cfg.strip_gpio_num = HAL_PIN_WS2812_EXT;
  ext_cfg.max_leds = HAL_WS2812_EXT_COUNT;
  ext_cfg.led_model = LED_MODEL_WS2812;
  ext_cfg.color_component_format = fmt;
  led_strip_rmt_config_t ext_rmt = {
      .clk_src = RMT_CLK_SRC_DEFAULT,
      .resolution_hz = 10 * 1000 * 1000,
      .mem_block_symbols = kRmtExtMemSymbols,
      .flags = {.with_dma = false},
  };
  esp_err_t ext_err = led_strip_new_rmt_device(&ext_cfg, &ext_rmt, &s_ext_strip);
  if (ext_err != ESP_OK) {
    ESP_LOGW(TAG, "ext WS2812 init failed (GPIO %d): %s",
             (int)HAL_PIN_WS2812_EXT, esp_err_to_name(ext_err));
    s_ext_strip = nullptr;
  } else {
    led_strip_clear(s_ext_strip);
    ESP_LOGI(TAG, "ext WS2812 GPIO %d, count %u, max_duty=%u%%, rmt_mem=%u",
             (int)HAL_PIN_WS2812_EXT, (unsigned)HAL_WS2812_EXT_COUNT,
             (unsigned)HAL_WS2812_EXT_MAX_DUTY, (unsigned)kRmtExtMemSymbols);
  }
#endif
  return true;
}

static uint8_t scale_duty(uint8_t c) {
  return (uint8_t)(((uint16_t)c * (uint16_t)HAL_WS2812_MAX_DUTY) / 100u);
}

#if defined(HAL_HAS_WS2812_EXT) && HAL_HAS_WS2812_EXT
static uint8_t scale_ext_duty(uint8_t c) {
  return (uint8_t)(((uint16_t)c * (uint16_t)HAL_WS2812_EXT_MAX_DUTY) / 100u);
}
#endif

void ledSetRgb(uint8_t r, uint8_t g, uint8_t b) {
  if (!s_strip) return;
  const uint8_t sr = scale_duty(r);
  const uint8_t sg = scale_duty(g);
  const uint8_t sb = scale_duty(b);
  for (uint32_t i = 0; i < (uint32_t)HAL_WS2812_COUNT; ++i) {
    led_strip_set_pixel(s_strip, i, sr, sg, sb);
  }
  led_strip_refresh(s_strip);
}

void ledSetPixel(uint16_t i, uint8_t r, uint8_t g, uint8_t b) {
  if (!s_strip) return;
  if (i >= (uint16_t)HAL_WS2812_COUNT) return;
  led_strip_set_pixel(s_strip, i, scale_duty(r), scale_duty(g), scale_duty(b));
}

void ledRefresh() {
  if (!s_strip) return;
  led_strip_refresh(s_strip);
}

void ledClear() {
  if (!s_strip) return;
  led_strip_clear(s_strip);
}

#if defined(HAL_HAS_WS2812_EXT) && HAL_HAS_WS2812_EXT
bool ledExtPresent() { return s_ext_strip != nullptr; }
uint16_t ledExtPixelCount() { return s_ext_strip ? (uint16_t)HAL_WS2812_EXT_COUNT : 0; }

void ledExtSetRgb(uint8_t r, uint8_t g, uint8_t b) {
  if (!s_ext_strip) return;
  const uint8_t sr = scale_ext_duty(r);
  const uint8_t sg = scale_ext_duty(g);
  const uint8_t sb = scale_ext_duty(b);
  for (uint32_t i = 0; i < (uint32_t)HAL_WS2812_EXT_COUNT; ++i) {
    led_strip_set_pixel(s_ext_strip, i, sr, sg, sb);
  }
  led_strip_refresh(s_ext_strip);
}

void ledExtSetPixel(uint16_t i, uint8_t r, uint8_t g, uint8_t b) {
  if (!s_ext_strip || i >= (uint16_t)HAL_WS2812_EXT_COUNT) return;
  led_strip_set_pixel(s_ext_strip, i, scale_ext_duty(r), scale_ext_duty(g), scale_ext_duty(b));
}

void ledExtRefresh() {
  if (!s_ext_strip) return;
  led_strip_refresh(s_ext_strip);
}

void ledExtClear() {
  if (!s_ext_strip) return;
  led_strip_clear(s_ext_strip);
}
#else
bool ledExtPresent() { return false; }
uint16_t ledExtPixelCount() { return 0; }
void ledExtSetRgb(uint8_t, uint8_t, uint8_t) {}
void ledExtSetPixel(uint16_t, uint8_t, uint8_t, uint8_t) {}
void ledExtRefresh() {}
void ledExtClear() {}
#endif

}  // namespace geelen_hal

#else  // !HAL_HAS_WS2812

namespace geelen_hal {

bool ledPresent() { return false; }
uint16_t ledPixelCount() { return 0; }
bool ledInit() { return false; }
void ledSetRgb(uint8_t, uint8_t, uint8_t) {}
void ledSetPixel(uint16_t, uint8_t, uint8_t, uint8_t) {}
void ledRefresh() {}
void ledClear() {}
bool ledExtPresent() { return false; }
uint16_t ledExtPixelCount() { return 0; }
void ledExtSetRgb(uint8_t, uint8_t, uint8_t) {}
void ledExtSetPixel(uint16_t, uint8_t, uint8_t, uint8_t) {}
void ledExtRefresh() {}
void ledExtClear() {}

}  // namespace geelen_hal

#endif
