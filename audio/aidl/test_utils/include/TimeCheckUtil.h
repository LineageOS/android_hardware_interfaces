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

#pragma once

#include <memory>
#include <string>
#include <string_view>

#include <mediautils/TimeCheck.h>

namespace android::hardware::audio::common::testing {

namespace detail {
void logTimeCheckTimeout(const std::string& tag, float elapsedMs);
}  // namespace detail

/**
 * Resolves the PIDs of the audio HAL services and registers them with TimeCheck.
 * This allows TimeCheck to signal the HAL processes on timeout.
 * Should be called once during test setup.
 * Returns true if PIDs were successfully registered.
 */
bool setAudioHalPidsForTimeCheck();

template <typename T>
class TimeCheckProxy {
  public:
    TimeCheckProxy() = default;
    TimeCheckProxy(std::shared_ptr<T> ptr, const std::string& tag) : mPtr(ptr), mTag(tag) {}

    T* get() const { return mPtr.get(); }
    std::shared_ptr<T> getSharedPtr() const { return mPtr; }
    void reset() { mPtr.reset(); }
    explicit operator bool() const { return mPtr != nullptr; }

    TimeCheckProxy& operator=(std::nullptr_t) {
        mPtr = nullptr;
        return *this;
    }

    friend bool operator==(const TimeCheckProxy& proxy, std::nullptr_t) {
        return proxy.mPtr == nullptr;
    }
    friend bool operator==(std::nullptr_t, const TimeCheckProxy& proxy) {
        return proxy.mPtr == nullptr;
    }
    friend bool operator!=(const TimeCheckProxy& proxy, std::nullptr_t) {
        return proxy.mPtr != nullptr;
    }
    friend bool operator!=(std::nullptr_t, const TimeCheckProxy& proxy) {
        return proxy.mPtr != nullptr;
    }

    struct MethodProxy {
        T* const ptr;
        std::unique_ptr<android::mediautils::TimeCheck> timeCheck;

        MethodProxy(T* p, const std::string& tag) : ptr(p) {
            if (ptr != nullptr) {
                timeCheck = std::make_unique<android::mediautils::TimeCheck>(
                        tag,
                        [tag](bool timeout, float elapsedMs) {
                            if (timeout) {
                                detail::logTimeCheckTimeout(tag, elapsedMs);
                            }
                        },
                        android::mediautils::TimeCheck::getDefaultTimeoutDuration(),
                        android::mediautils::TimeCheck::getDefaultSecondChanceDuration(),
                        android::mediautils::TimeCheck::TimeoutBehavior::KILL_HAL);
            }
        }

        T* operator->() const { return ptr; }
    };

    MethodProxy operator->() const { return MethodProxy(mPtr.get(), mTag); }

  private:
    std::shared_ptr<T> mPtr;
    std::string mTag;
};

class FmqTimeCheck : public android::mediautils::TimeCheck {
  public:
    explicit FmqTimeCheck(std::string_view tag);

    /**
     * Returns the timeout duration in nanoseconds to be used for FMQ blocking operations.
     * Calculated as the sum of TimeCheck default timeout and second chance duration,
     * plus a 1-second safety margin.
     */
    static int64_t getTimeoutNanos();
};

}  // namespace android::hardware::audio::common::testing
