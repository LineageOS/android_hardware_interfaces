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

#include <poll.h>
#include <sys/eventfd.h>

#include <android-base/unique_fd.h>

#include "StreamAlsaBase.h"

namespace aidl::android::hardware::audio::core {

// This implementation relies on 'PCM_NONBLOCK' mode with ALSA
// (configured by 'StreamPrimary', and simulates blocking behavior by
// itself, in the userland. This is done to avoid stalls in the ALSA
// kernel driver because under QEMU they can lead to stalling of the
// entire vCPU executing the audio I/O thread.
class StreamAlsaNonBlock : public StreamAlsaBase {
  public:
    StreamAlsaNonBlock(StreamContext* context, const Metadata& metadata, int readWriteRetries);
    ~StreamAlsaNonBlock();

    // Methods of 'DriverInterface'.
    ::android::status_t init(DriverCallbackInterface* callback) override;
    ::android::status_t standby() override;
    ::android::status_t start() override;
    ::android::status_t transfer(void* buffer, size_t frameCount, size_t* actualFrameCount,
                                 int32_t* latencyMs) override;
    ::android::status_t pause() override;
    ::android::status_t flush() override;
    ::android::status_t refinePosition(StreamDescriptor::Position* position) override;
    void shutdown() override;

    // Override from StreamCommonInterface to allow interrupting the blocking simulator
    ndk::ScopedAStatus prepareToClose() override;

  private:
    static std::optional<struct pcm_config> generatePcmConfig(StreamContext* context,
                                                              const Metadata& metadata);
    int64_t getPipelineLatencyFrames() const;

    const ::android::base::unique_fd mExitRequestFd;
    bool mIsFailed = false;
    int64_t mStartTimeNs = 0;
    int64_t mPacedFrames = 0;
    int64_t mLastReportedFrames = 0;
};

}  // namespace aidl::android::hardware::audio::core
