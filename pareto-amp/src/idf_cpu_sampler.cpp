#include "idf_cpu_sampler.h"

#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "esp_freertos_hooks.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <atomic>
#include <cstdlib>
#include <cstring>

namespace geelen_idf {

namespace {

static const char* TAG = "cpu-sampler";
static std::atomic<uint8_t> s_cpu_pct[portNUM_PROCESSORS];

#if (configUSE_TRACE_FACILITY == 1) && (configGENERATE_RUN_TIME_STATS == 1)

static void sampler_task(void*) {
  TaskStatus_t* arr = nullptr;
  UBaseType_t cap = 0;

  bool have_prev = false;
  uint32_t prev_total = 0;
  uint32_t prev_idle[portNUM_PROCESSORS] = {0};
  bool prev_seen[portNUM_PROCESSORS] = {false};

  for (;;) {
    UBaseType_t n = uxTaskGetNumberOfTasks() + 4;
    if (n > cap) {
      TaskStatus_t* grown = (TaskStatus_t*)heap_caps_realloc(
          arr, n * sizeof(TaskStatus_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
      if (grown) {
        arr = grown;
        cap = n;
      }
    }

    if (arr && cap > 0) {
      uint32_t total = 0;
      UBaseType_t got = uxTaskGetSystemState(arr, cap, &total);
      uint32_t idle_rt[portNUM_PROCESSORS] = {0};
      bool seen[portNUM_PROCESSORS] = {false};

      for (UBaseType_t i = 0; i < got; ++i) {
        const char* nm = arr[i].pcTaskName;
        if (!nm) continue;
#if portNUM_PROCESSORS > 1
        if (strcmp(nm, "IDLE0") == 0) {
          idle_rt[0] = arr[i].ulRunTimeCounter;
          seen[0] = true;
        } else if (strcmp(nm, "IDLE1") == 0) {
          idle_rt[1] = arr[i].ulRunTimeCounter;
          seen[1] = true;
        }
#else
        if (strcmp(nm, "IDLE") == 0 || strcmp(nm, "IDLE0") == 0) {
          idle_rt[0] = arr[i].ulRunTimeCounter;
          seen[0] = true;
        }
#endif
      }

      if (have_prev) {
        const uint32_t d_total = total - prev_total;
        if (d_total > 0) {
          for (int i = 0; i < portNUM_PROCESSORS; ++i) {
            if (!seen[i] || !prev_seen[i]) continue;
            const uint32_t d_idle = idle_rt[i] - prev_idle[i];
            uint32_t pct_idle = (uint32_t)(((uint64_t)d_idle * 100ULL + d_total / 2U) / d_total);
            if (pct_idle > 100u) pct_idle = 100u;
            s_cpu_pct[i].store((uint8_t)(100u - pct_idle), std::memory_order_relaxed);
          }
        }
      }

      prev_total = total;
      for (int i = 0; i < portNUM_PROCESSORS; ++i) {
        prev_idle[i] = idle_rt[i];
        prev_seen[i] = seen[i];
      }
      have_prev = true;
    }

    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

#else

// Fallback when FreeRTOS runtime stats are disabled.
static std::atomic<uint32_t> s_idle_count[portNUM_PROCESSORS];
static uint64_t s_idle_peak = 1;

static bool IRAM_ATTR idle_hook_cpu0() {
  s_idle_count[0].fetch_add(1, std::memory_order_relaxed);
  return true;
}

#if portNUM_PROCESSORS > 1
static bool IRAM_ATTR idle_hook_cpu1() {
  s_idle_count[1].fetch_add(1, std::memory_order_relaxed);
  return true;
}
#endif

static void sampler_task(void*) {
  uint32_t prev[portNUM_PROCESSORS] = {0};
  for (int i = 0; i < portNUM_PROCESSORS; ++i) {
    prev[i] = s_idle_count[i].load(std::memory_order_relaxed);
  }
  uint64_t prev_us = esp_timer_get_time();

  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    const uint64_t now_us = esp_timer_get_time();
    const uint64_t dt_us = now_us - prev_us;
    prev_us = now_us;
    if (dt_us == 0) continue;

    uint64_t per_s[portNUM_PROCESSORS] = {0};
    for (int i = 0; i < portNUM_PROCESSORS; ++i) {
      const uint32_t cur = s_idle_count[i].load(std::memory_order_relaxed);
      const uint32_t delta = cur - prev[i];
      prev[i] = cur;
      per_s[i] = (uint64_t)delta * 1000000ULL / dt_us;
      if (per_s[i] > s_idle_peak) s_idle_peak = per_s[i];
    }

    for (int i = 0; i < portNUM_PROCESSORS; ++i) {
      uint64_t pct_idle = per_s[i] * 100ULL / s_idle_peak;
      if (pct_idle > 100) pct_idle = 100;
      s_cpu_pct[i].store((uint8_t)(100u - (uint32_t)pct_idle), std::memory_order_relaxed);
    }
  }
}

#endif  // configUSE_TRACE_FACILITY && configGENERATE_RUN_TIME_STATS

}  // namespace

bool cpuSamplerStart() {
  for (int i = 0; i < portNUM_PROCESSORS; ++i) {
    s_cpu_pct[i].store(0, std::memory_order_relaxed);
  }

#if !((configUSE_TRACE_FACILITY == 1) && (configGENERATE_RUN_TIME_STATS == 1))
  for (int i = 0; i < portNUM_PROCESSORS; ++i) {
    s_idle_count[i].store(0, std::memory_order_relaxed);
  }
  esp_err_t err = esp_register_freertos_idle_hook_for_cpu(idle_hook_cpu0, 0);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "idle hook cpu0 registration failed: %d", err);
    return false;
  }
#if portNUM_PROCESSORS > 1
  err = esp_register_freertos_idle_hook_for_cpu(idle_hook_cpu1, 1);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "idle hook cpu1 registration failed: %d", err);
  }
#endif
#endif

  // Keep task stack in internal DRAM per FreeRTOS stack rule.
  BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
      sampler_task, "cpu-sample", 2560, nullptr, /*prio*/ 1, nullptr,
      /*core*/ 0, MALLOC_CAP_INTERNAL);
  if (ok != pdPASS) {
    ESP_LOGW(TAG, "sampler task create failed");
    return false;
  }
  return true;
}

void cpuSamplerRead(uint8_t& core0_pct, uint8_t& core1_pct) {
  core0_pct = s_cpu_pct[0].load(std::memory_order_relaxed);
#if portNUM_PROCESSORS > 1
  core1_pct = s_cpu_pct[1].load(std::memory_order_relaxed);
#else
  core1_pct = 0;
#endif
}

}  // namespace geelen_idf
