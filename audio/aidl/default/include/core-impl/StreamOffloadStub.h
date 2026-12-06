/*
 * Copyright (C) 2025 The Android Open Source Project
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

#include <mutex>
#include <optional>
#include <set>
#include <string>

#include <DspClipState.h>
#include "core-impl/DriverStubImpl.h"
#include "core-impl/Stream.h"

namespace aidl::android::hardware::audio::core {

namespace offload {

struct DspSimulatorState {
    int64_t simulatePlayback(int64_t timeBeginNs, int64_t timeEndNs) REQUIRES(lock);

    static constexpr int64_t kSkipBufferNotifyFrames = -1;

    const ::aidl::android::media::audio::common::AudioFormatDescription format;
    const int sampleRate;
    const int64_t earlyNotifyFrames;
    DriverCallbackInterface* callback = nullptr;  // set before starting DSP worker
    std::mutex lock;
    ::android::hardware::audio::common::DspClipState clips GUARDED_BY(lock);
    int bitRatePerSecond GUARDED_BY(lock) = 0;
    int64_t bufferFramesLeft GUARDED_BY(lock) = 0;
    int64_t bufferNotifyFrames GUARDED_BY(lock) = kSkipBufferNotifyFrames;
    StreamDescriptor::DrainMode draining GUARDED_BY(lock) =
            StreamDescriptor::DrainMode::DRAIN_UNSPECIFIED;
    int64_t totalFramesPlayed GUARDED_BY(lock) = 0;
    int64_t lastReportedFrames GUARDED_BY(lock) = 0;
    bool isClipStateNotifySent GUARDED_BY(lock) = false;
};

class DspSimulatorLogic : public ::android::hardware::audio::common::StreamLogic {
  protected:
    explicit DspSimulatorLogic(DspSimulatorState& sharedState) : mSharedState(sharedState) {}
    std::string init() override;
    Status cycle() override;

  private:
    DspSimulatorState& mSharedState;
};

class DspSimulatorWorker
    : public ::android::hardware::audio::common::StreamWorker<DspSimulatorLogic> {
  public:
    explicit DspSimulatorWorker(DspSimulatorState& sharedState)
        : ::android::hardware::audio::common::StreamWorker<DspSimulatorLogic>(sharedState) {}
};

}  // namespace offload

struct MpegFrameState {
    size_t bytesPending = 0;
    // True if the frame contains actual audio samples, false if it's metadata.
    bool isAudioFrame = false;
    int frameSize = 0;
    size_t totalFrameLengthBytes = 0;
};

class DriverOffloadStubImpl : public DriverStubImpl {
  public:
    explicit DriverOffloadStubImpl(
            const StreamContext& context,
            const std::optional<::aidl::android::media::audio::common::AudioOffloadInfo>&
                    offloadInfo);
    ::android::status_t init(DriverCallbackInterface* callback) override;
    ::android::status_t drain(StreamDescriptor::DrainMode drainMode) override;
    ::android::status_t flush() override;
    ::android::status_t pause() override;
    ::android::status_t start() override;
    ::android::status_t transfer(void* buffer, size_t frameCount, size_t* actualFrameCount,
                                 int32_t* latencyMs) override;
    ::android::status_t flushFromFrame(
            ::aidl::android::media::audio::common::FlushFromFrameAccuracy accuracy,
            int32_t position, int32_t* flushFromPosition) override;
    void shutdown() override;

    ::android::status_t refinePosition(StreamDescriptor::Position* position) override;
    void updateOffloadMetadata(
            const ::aidl::android::hardware::audio::common::AudioOffloadMetadata& offloadMetadata);

  private:
    ::android::status_t startWorkerIfNeeded();
    ::android::status_t handleApeTransfer(void* buffer, size_t frameCount, size_t* actualFrameCount)
            REQUIRES(mState.lock);
    ::android::status_t handleMpegTransfer(void* buffer, size_t frameCount,
                                           size_t* actualFrameCount) REQUIRES(mState.lock);
    ::android::status_t handlePcmTransfer(void* buffer, size_t frameCount, size_t* actualFrameCount)
            REQUIRES(mState.lock);
    ::android::status_t (DriverOffloadStubImpl::*mTransferHandler)(void*, size_t, size_t*);

    const int64_t mBufferNotifyFrames;
    const int32_t mSafeMarginForFlushFromFrames;
    offload::DspSimulatorState mState;
    std::optional<offload::DspSimulatorWorker> mDspWorker;
    bool mDspWorkerStarted = false;
    MpegFrameState mMpegFrameState;
    bool mNextTransferStartsNewClip GUARDED_BY(mState.lock) = true;
    int64_t mPreviousTransferNs = -1;
    int64_t mPendingDelayFrames GUARDED_BY(mState.lock) = 0;
    int64_t mPendingPaddingFrames GUARDED_BY(mState.lock) = 0;
};

class StreamOffloadStub : public StreamCommonImpl, public DriverOffloadStubImpl {
  public:
    static const std::set<std::string>& getSupportedEncodings();

    StreamOffloadStub(StreamContext* context, const Metadata& metadata,
                      const ::aidl::android::media::audio::common::AudioOffloadInfo& offloadInfo);
    ~StreamOffloadStub();
};

class StreamOutOffloadStub final : public StreamOut, public StreamOffloadStub {
  public:
    friend class ndk::SharedRefBase;
    StreamOutOffloadStub(
            StreamContext&& context,
            const ::aidl::android::hardware::audio::common::SourceMetadata& sourceMetadata,
            const std::optional<::aidl::android::media::audio::common::AudioOffloadInfo>&
                    offloadInfo);

    ndk::ScopedAStatus updateOffloadMetadata(
            const ::aidl::android::hardware::audio::common::AudioOffloadMetadata&
                    in_offloadMetadata) override;

  private:
    void onClose(StreamDescriptor::State) override { defaultOnClose(); }
};

}  // namespace aidl::android::hardware::audio::core
