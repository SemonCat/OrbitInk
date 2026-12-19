#pragma once

// Owned simulator adapter: a timed task-notification wait for the firmware's render task.
//
// The pinned crosspoint-simulator's ulTaskNotifyTake() (src/freertos/task.h) ignores ticksToWait
// and always blocks until notified, so a render task waiting with a finite timeout -- the reader's
// idle next-page preload (ActivityManager::renderTaskLoop) -- would never time out on the host.
// This waits on the same per-task mutex, condition variable and counter that the simulator's
// xTaskNotify() signals, and honours the timeout. Notification semantics are the simulator's own
// (one notification consumed per wake, return 1), so render counts on the host do not change.
// Returns 0 on a timeout with no notification, as FreeRTOS does. Never compiled into device
// firmware, which keeps native FreeRTOS ulTaskNotifyTake(); the dependency is not patched.

#ifdef SIMULATOR

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <chrono>
#include <cstdint>
#include <mutex>

inline uint32_t crossfadeSimTaskNotifyTake(const uint32_t ticksToWait) {
  SimTaskHandle* task = xTaskGetCurrentTaskHandle();
  std::unique_lock<std::mutex> lock(task->mtx);
  const auto notified = [task] { return task->notifyCount > 0; };
  if (ticksToWait == portMAX_DELAY) {
    task->cv.wait(lock, notified);
  } else if (!task->cv.wait_for(lock, std::chrono::milliseconds(static_cast<int64_t>(ticksToWait) * portTICK_PERIOD_MS),
                                notified)) {
    return 0;
  }
  task->notifyCount--;
  return 1;
}

#endif  // SIMULATOR
