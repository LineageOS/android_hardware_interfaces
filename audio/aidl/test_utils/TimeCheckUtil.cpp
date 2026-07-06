/*
 * Copyright (C) 2026 The Android Open Source Project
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

#include "TimeCheckUtil.h"

#include <chrono>
#include <set>
#include <string>
#include <vector>

#define LOG_TAG "VtsHalAudioCore.TimeCheck"
#include <android-base/logging.h>
#include <binder/IServiceManager.h>
#include <mediautils/TimeCheck.h>

using namespace std::chrono_literals;

namespace android::hardware::audio::common::testing {

namespace {

std::vector<pid_t> getAudioHalPids() {
    std::vector<pid_t> pids;
    android::sp<android::IServiceManager> sm = android::defaultServiceManager();
    if (sm == nullptr) {
        LOG(ERROR) << "Failed to get default service manager (libbinder)";
        return pids;
    }
    std::vector<android::IServiceManager::ServiceDebugInfo> debugInfos = sm->getServiceDebugInfo();
    std::set<pid_t> uniquePids;
    for (const auto& info : debugInfos) {
        if (info.name.starts_with("android.hardware.audio")) {
            if (info.pid > 0) {
                uniquePids.insert(info.pid);
            }
        }
    }
    pids.assign(uniquePids.begin(), uniquePids.end());
    if (pids.empty()) {
        LOG(WARNING) << "No audio HAL PIDs found in service manager";
    }
    return pids;
}

}  // namespace

bool setAudioHalPidsForTimeCheck() {
    const auto timeout = 1s;
    const auto deadline = std::chrono::system_clock::now() + timeout;
    do {
        const auto pids = getAudioHalPids();
        if (!pids.empty()) {
            std::vector<pid_t> existingPids = android::mediautils::TimeCheck::getAudioHalPids();
            std::set<pid_t> combined(existingPids.begin(), existingPids.end());
            combined.insert(pids.begin(), pids.end());
            std::vector<pid_t> combinedVec(combined.begin(), combined.end());
            if (combinedVec != existingPids) {
                android::mediautils::TimeCheck::setAudioHalPids(combinedVec);
            }
            return true;
        }
    } while (std::chrono::system_clock::now() < deadline);
    LOG(WARNING) << "No audio HAL PIDs found in service manager within " << timeout;
    return false;
}

namespace detail {

void logTimeCheckTimeout(const std::string& tag, float elapsedMs) {
    LOG(ERROR) << "TimeCheck timeout for tag: " << tag << " after " << elapsedMs << " ms";
}

}  // namespace detail

// Note: the timeout duration differs between physical and virtual devices.

FmqTimeCheck::FmqTimeCheck(std::string_view tag)
    : android::mediautils::TimeCheck(
              tag,
              [tag = std::string(tag)](bool timeout, float elapsedMs) {
                  if (timeout) {
                      LOG(ERROR) << "TimeCheck timeout for " << tag << " after " << elapsedMs
                                 << " ms";
                  }
              },
              android::mediautils::TimeCheck::getDefaultTimeoutDuration(),
              android::mediautils::TimeCheck::getDefaultSecondChanceDuration(),
              android::mediautils::TimeCheck::TimeoutBehavior::KILL_HAL) {}

// static
int64_t FmqTimeCheck::getTimeoutNanos() {
    static const int64_t result = []() {
        auto totalDuration = android::mediautils::TimeCheck::getDefaultTimeoutDuration() +
                             android::mediautils::TimeCheck::getDefaultSecondChanceDuration();
        auto fmqDuration = totalDuration + std::chrono::seconds(1);
        return std::chrono::duration_cast<std::chrono::nanoseconds>(fmqDuration).count();
    }();
    return result;
}

}  // namespace android::hardware::audio::common::testing
