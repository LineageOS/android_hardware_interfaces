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

#include "bluetooth_hal/util/logging.h"

#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <string>

#include "android-base/logging.h"

namespace bluetooth_hal::util {

using ::android::base::DEBUG;
using ::android::base::ERROR;
using ::android::base::FATAL;
using ::android::base::FATAL_WITHOUT_ABORT;
using ::android::base::INFO;
using ::android::base::LogSeverity;
using ::android::base::VERBOSE;
using ::android::base::WARNING;

namespace {

// Static lookup table for log severity characters to avoid switch/branching.
// Order matches android-base LogSeverity enum: V, D, I, W, E, F, F
static const char kSeverityChars[] = {'V', 'D', 'I', 'W', 'E', 'F', 'F'};

}  // namespace

std::string Logger::GetLogFormatTimestamp(LogSeverity severity) {
    const auto now = std::chrono::system_clock::now();
    const auto now_ms = std::chrono::time_point_cast<std::chrono::milliseconds>(now);
    const std::time_t now_c = std::chrono::system_clock::to_time_t(now);
    const int milliseconds = now_ms.time_since_epoch().count() % 1000;

    struct tm now_tm;
    localtime_r(&now_c, &now_tm);

    char severity_char = 'U';
    if (static_cast<size_t>(severity) < sizeof(kSeverityChars)) {
        severity_char = kSeverityChars[severity];
    }

    char buffer[32];
    // Format: MM-DD HH:MM:SS.sss L (plus trailing space to support "L : " format)
    int len = snprintf(buffer, sizeof(buffer), "%02d-%02d %02d:%02d:%02d.%03d %c ",
                       now_tm.tm_mon + 1, now_tm.tm_mday, now_tm.tm_hour, now_tm.tm_min,
                       now_tm.tm_sec, milliseconds, severity_char);

    return std::string(buffer, len);
}

std::string Logger::GetLogFormatTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto now_ms = std::chrono::time_point_cast<std::chrono::milliseconds>(now);
    const std::time_t now_c = std::chrono::system_clock::to_time_t(now);
    const int milliseconds = now_ms.time_since_epoch().count() % 1000;

    struct tm now_tm;
    localtime_r(&now_c, &now_tm);

    char buffer[32];
    int len = snprintf(buffer, sizeof(buffer), "%02d-%02d %02d:%02d:%02d.%03d", now_tm.tm_mon + 1,
                       now_tm.tm_mday, now_tm.tm_hour, now_tm.tm_min, now_tm.tm_sec, milliseconds);

    return std::string(buffer, len);
}

std::string Logger::GetFileFormatTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t now_c = std::chrono::system_clock::to_time_t(now);

    struct tm now_tm;
    localtime_r(&now_c, &now_tm);

    char buffer[32];
    int len = snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d_%02d-%02d-%02d",
                       now_tm.tm_year + 1900, now_tm.tm_mon + 1, now_tm.tm_mday, now_tm.tm_hour,
                       now_tm.tm_min, now_tm.tm_sec);

    return std::string(buffer, len);
}

void Logger::WriteToKernelLog(const std::string& message) {
    LOG(INFO) << __func__;
    int kmsg_fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (kmsg_fd < 0) {
        LOG(ERROR) << __func__ << ": Failed to open /dev/kmsg";
        return;
    }

    const std::string formatted_message = "bluetooth_hal: " + message + "\n";
    if (write(kmsg_fd, formatted_message.c_str(), formatted_message.length()) < 0) {
        LOG(ERROR) << __func__ << ": Failed to write to /dev/kmsg";
    }
    close(kmsg_fd);
}

}  // namespace bluetooth_hal::util
