/*
 * Copyright 2025 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "bluetooth_hal.wakelock_watchdog"

#include "bluetooth_hal/util/power/wakelock_watchdog.h"

#include <chrono>
#include <csignal>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "android-base/logging.h"
#include "bluetooth_hal/debug/debug_central.h"
#include "bluetooth_hal/hal_types.h"
#include "bluetooth_hal/util/flags.h"
#include "bluetooth_hal/util/power/wakelock_util.h"
#include "bluetooth_hal/util/system_call_wrapper.h"
#include "bluetooth_hal/util/timer_manager.h"

namespace bluetooth_hal::util::power {

using ::bluetooth_hal::debug::DebugCentral;
using ::bluetooth_hal::util::SystemCallWrapper;

class WakelockWatchdogImpl : public WakelockWatchdog {
  public:
    void Start(WakeSource source) override;
    void Stop(WakeSource source) override;
    void Pause() override;
    void Resume() override;
    void Bite(WakeSource source, pid_t tid) override;

  private:
    void WatchdogTimerExpired();
    void Bark(WakeSource source, int remain_time);

    struct WatchdogInfo {
        int remain_time;
        pid_t tid;
    };

    std::recursive_mutex mutex_;
    Timer watchdog_timer_;
    std::unordered_map<WakeSource, WatchdogInfo> watchdog_map_;
    static constexpr int kWatchdogBarkMs = 1000;
    static const std::unordered_map<WakeSource, int> kWatchdogMs;
    static const std::unordered_map<WakeSource, std::string> kWatchdogBiteMessage;
    bool watchdog_paused_;
};

const std::unordered_map<WakeSource, int> WakelockWatchdogImpl::kWatchdogMs = {
        {WakeSource::kSnoopLogger, 4000},  //  4 seconds for Snoop Logger timeout.
        {WakeSource::kTx, 5000},           //  5 seconds for TX timeout.
        {WakeSource::kRx, 5000},           //  5 seconds for RX timeout.
        {WakeSource::kHciBusy, 10000},     // 10 seconds for HCI timeout.
        {WakeSource::kRouterTask, 10000},  // 10 seconds for Router Task timeout.
        {WakeSource::kTransport, 20000},   // 20 seconds for Transport timeout.
        {WakeSource::kInitialize, 20000},  // 20 seconds for HAL Initialization.
        {WakeSource::kClose, 20000},       // 20 seconds for HAL Closing.
};

const std::unordered_map<WakeSource, std::string> WakelockWatchdogImpl::kWatchdogBiteMessage = {
        {WakeSource::kSnoopLogger, "wakelock watchdog BITE due to Snoop Logger timeout!"},
        {WakeSource::kTx, "wakelock watchdog BITE due to TX timeout!"},
        {WakeSource::kRx, "wakelock watchdog BITE due to unable to complete RX!"},
        {WakeSource::kHciBusy, "wakelock watchdog BITE due to HCI timeout!"},
        {WakeSource::kRouterTask, "wakelock watchdog BITE due to Router Task timeout!"},
        {WakeSource::kInitialize, "wakelock watchdog BITE due to initialize timeout!"},
        {WakeSource::kClose, "wakelock watchdog BITE due to close timeout!"},
};

void WakelockWatchdogImpl::Start(WakeSource source) {
    std::scoped_lock<std::recursive_mutex> lock(mutex_);
    if (!watchdog_timer_.IsScheduled()) {
        watchdog_timer_.Schedule(std::bind_front(&WakelockWatchdogImpl::WatchdogTimerExpired, this),
                                 std::chrono::milliseconds{kWatchdogBarkMs});
    }
    watchdog_map_[source] = {kWatchdogMs.at(source), SystemCallWrapper::GetWrapper().Gettid()};
}

void WakelockWatchdogImpl::Stop(WakeSource source) {
    std::scoped_lock<std::recursive_mutex> lock(mutex_);
    watchdog_map_.erase(source);

    if (watchdog_map_.empty() && watchdog_timer_.IsScheduled()) {
        watchdog_timer_.Cancel();
    }
}

void WakelockWatchdogImpl::Pause() {
    std::scoped_lock<std::recursive_mutex> lock(mutex_);
    HAL_LOG(WARNING) << __func__ << ": Watchdog is paused!";
    watchdog_paused_ = true;
}

void WakelockWatchdogImpl::Resume() {
    std::scoped_lock<std::recursive_mutex> lock(mutex_);
    HAL_LOG(INFO) << __func__ << ": Watchdog is resumed";
    watchdog_paused_ = false;
}

void WakelockWatchdogImpl::WatchdogTimerExpired() {
    std::scoped_lock<std::recursive_mutex> lock(mutex_);
    if (watchdog_map_.empty()) {
        return;
    }

    for (auto it = watchdog_map_.begin(); it != watchdog_map_.end();) {
        if (watchdog_paused_) break;
        WakeSource source = it->first;
        it->second.remain_time -= kWatchdogBarkMs;
        int remain_time = it->second.remain_time;
        pid_t tid = it->second.tid;

        if (remain_time <= 0) {
            Bite(source, tid);
            it = watchdog_map_.erase(it);
            continue;
        }
        if (source != WakeSource::kTransport && remain_time <= (kWatchdogMs.at(source)) / 2) {
            // Watchdog bark and print warning log when it is close to bite.
            Bark(source, remain_time);
        }
        ++it;
    }

    watchdog_timer_.Schedule(std::bind_front(&WakelockWatchdogImpl::WatchdogTimerExpired, this),
                             std::chrono::milliseconds{kWatchdogBarkMs});
}

void WakelockWatchdogImpl::Bark(WakeSource source, int remain_time) {
    ANCHOR_LOG_WARNING(AnchorType::kWatchdog)
            << ": Watchdog BARK! WakeSource = " << WakelockUtil::WakeSourceToString(source)
            << ", remain time = " << remain_time << "ms.";
}

void WakelockWatchdogImpl::Bite(WakeSource source, pid_t tid) {
    if (source == WakeSource::kTransport ||
        (source == WakeSource::kSnoopLogger && IS_FLAG_ENABLED(vnd_snoop_logger_evict_mode))) {
        // Long Transport/SnoopLogger wakelock can happen in heavy BT traffic, print log here
        // as a nice-to-have battery information instead of crash.
        ANCHOR_LOG(AnchorType::kWatchdog)
                << "Long " << WakelockUtil::WakeSourceToString(source) << " wakelock detected.";
        Start(source);
        return;
    }

    LOG(ERROR) << __func__ << ": wakelock watchdog BITE!";
    DebugCentral::Get().DumpPartialHalLogToLogcat();

    std::string message = "wakelock watchdog BITE!";
    if (kWatchdogBiteMessage.find(source) != kWatchdogBiteMessage.end()) {
        message = kWatchdogBiteMessage.at(source);
    }

    auto& scw = SystemCallWrapper::GetWrapper();
    scw.SetAbortMessage(message.c_str());

    // HciBusy is an external error which does not need to crash a specific thread.
    if (source != WakeSource::kHciBusy) {
        LOG(ERROR) << message << " Crashing thread " << tid;
        const pid_t pid = scw.Getpid();
        siginfo_t siginfo = {
                .si_signo = SIGABRT,
                .si_code = SI_QUEUE,
                .si_pid = pid,
                .si_uid = scw.Getuid(),
        };
        siginfo.si_value.sival_ptr = const_cast<void*>(static_cast<const void*>(message.c_str()));
        if (scw.RtTgsigqueueinfo(pid, tid, SIGABRT, &siginfo) == 0) {
#ifndef UNIT_TEST
            // Wait for the target thread to receive the signal and the process to die.
            std::this_thread::sleep_for(std::chrono::seconds(3));
#endif
        }
    }

#ifndef UNIT_TEST
    // Fallback to LOG(FATAL) if syscall failed or thread is still alive.
    LOG(FATAL) << message;
#endif
}

WakelockWatchdog& WakelockWatchdog::GetWatchdog() {
    static WakelockWatchdogImpl watchdog;
    return watchdog;
}

}  // namespace bluetooth_hal::util::power
