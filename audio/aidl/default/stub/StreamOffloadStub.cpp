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

#define LOG_TAG "AHAL_OffloadStream"
#include <Log.h>
#include <audio_utils/clock.h>
#include <error/Result.h>
#include <utils/SystemClock.h>

#include "ApeHeader.h"
#include "MpegAudioHeader.h"
#include "core-impl/StreamOffloadStub.h"

using aidl::android::hardware::audio::common::AudioOffloadMetadata;
using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioDevice;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::AudioOffloadInfo;
using aidl::android::media::audio::common::FlushFromFrameAccuracy;
using aidl::android::media::audio::common::MicrophoneInfo;
using android::hardware::audio::common::DspClipState;

namespace aidl::android::hardware::audio::core {

namespace offload {

static constexpr int32_t SAFE_FLUSH_FROM_MARGIN_IN_MS = 100;
static constexpr useconds_t PROCESSING_SLEEP_US = 5000;

int64_t DspSimulatorState::simulatePlayback(int64_t timeBeginNs, int64_t timeEndNs) {
    if (clips.empty()) return 0;
    const int64_t maxFramesToConsume = clips.currentDelayFramesLeft() + clips.currentFrames();
    int64_t framesToPlay = std::min(
            static_cast<int64_t>((timeEndNs - timeBeginNs) * sampleRate / NANOS_PER_SECOND),
            maxFramesToConsume);
    int64_t delayBefore = clips.currentDelayFramesLeft();
    int64_t framesBefore = framesToPlay;
    int64_t unitsConsumed = clips.consumeCurrent(&framesToPlay);
    int64_t rawPlayed = framesBefore - framesToPlay;
    int64_t delayAfter = clips.currentDelayFramesLeft();
    int64_t delayConsumed = delayBefore - delayAfter;
    int64_t presentedPlayed = std::max(static_cast<int64_t>(0), rawPlayed - delayConsumed);
    totalFramesPlayed += presentedPlayed;
    bufferFramesLeft = std::max<int64_t>(0, bufferFramesLeft - unitsConsumed);
    return presentedPlayed;
}

std::string DspSimulatorLogic::init() {
    return "";
}

DspSimulatorLogic::Status DspSimulatorLogic::cycle() {
    using DrainMode = StreamDescriptor::DrainMode;
    std::optional<std::pair<int64_t, bool>> clipNotify;
    int64_t bufferNotify = DspSimulatorState::kSkipBufferNotifyFrames;

    // Simulate playback.
    const int64_t timeBeginNs = ::android::uptimeNanos();
    usleep(PROCESSING_SLEEP_US);
    {
        std::lock_guard l(mSharedState.lock);
        LOG(VERBOSE) << __func__ << ": " << mSharedState.clips.log();

        mSharedState.simulatePlayback(timeBeginNs, ::android::uptimeNanos());
        int64_t clipFramesLeft = mSharedState.clips.currentFrames();
        bool hasNextClip = mSharedState.clips.hasNext();
        if (mSharedState.clips.empty()) {
            if (mSharedState.draining != DrainMode::DRAIN_UNSPECIFIED) {
                if (!mSharedState.isClipStateNotifySent) {
                    clipNotify = std::make_pair(static_cast<int64_t>(0), false);
                    mSharedState.isClipStateNotifySent = true;
                    mSharedState.draining = DrainMode::DRAIN_UNSPECIFIED;
                }
            }
        } else {
            const bool isDraining = (mSharedState.draining == DrainMode::DRAIN_EARLY_NOTIFY ||
                                     mSharedState.draining == DrainMode::DRAIN_ALL);
            const bool isEarly = (mSharedState.draining == DrainMode::DRAIN_EARLY_NOTIFY);
            if (isDraining && isEarly && !mSharedState.isClipStateNotifySent) {
                if (clipFramesLeft <= mSharedState.earlyNotifyFrames) {
                    clipNotify = std::make_pair(clipFramesLeft, hasNextClip);
                    mSharedState.isClipStateNotifySent = true;
                }
            } else if (clipFramesLeft == 0 && (isDraining || hasNextClip)) {
                if (isDraining) {
                    clipNotify = std::make_pair(clipFramesLeft, hasNextClip);
                    if (isEarly || !hasNextClip) {
                        mSharedState.draining = DrainMode::DRAIN_UNSPECIFIED;
                        mSharedState.isClipStateNotifySent = false;
                    }
                }
                int64_t unconsumedUnits = mSharedState.clips.removeCurrent();
                mSharedState.bufferFramesLeft =
                        std::max<int64_t>(0, mSharedState.bufferFramesLeft - unconsumedUnits);
            }

            if (mSharedState.bufferFramesLeft <= mSharedState.bufferNotifyFrames) {
                bufferNotify = mSharedState.bufferFramesLeft;
                mSharedState.bufferNotifyFrames = DspSimulatorState::kSkipBufferNotifyFrames;
            }
        }
    }

    if (bufferNotify != DspSimulatorState::kSkipBufferNotifyFrames) {
        LOG(DEBUG) << __func__ << ": sending onBufferStateChange: " << bufferNotify;
        mSharedState.callback->onBufferStateChange(bufferNotify);
    }
    if (clipNotify.has_value()) {
        LOG(DEBUG) << __func__ << ": sending onClipStateChange: " << clipNotify->first << ", "
                   << clipNotify->second;
        mSharedState.callback->onClipStateChange(clipNotify->first, clipNotify->second);
    }
    return Status::CONTINUE;
}

}  // namespace offload

using offload::DspSimulatorState;

DriverOffloadStubImpl::DriverOffloadStubImpl(const StreamContext& context,
                                             const std::optional<AudioOffloadInfo>&)
    : DriverStubImpl(context, 0 /*asyncSleepTimeUs*/),
      // Use quick notification: 9/10 of the buffer size as the watermark.
      mBufferNotifyFrames(static_cast<int64_t>(context.getBufferSizeInFrames()) * 9 / 10),
      mSafeMarginForFlushFromFrames(offload::SAFE_FLUSH_FROM_MARGIN_IN_MS *
                                    context.getSampleRate() / MILLIS_PER_SECOND),
      mState{context.getFormat(), context.getSampleRate(),
             250 /*earlyNotifyMs*/ * context.getSampleRate() / MILLIS_PER_SECOND} {
    if (mIsAsynchronous) {
        mDspWorker.emplace(mState);
    }
    LOG(INFO) << __func__ << " asynchronous? " << mIsAsynchronous;

    if (mState.format.encoding == "audio/x-ape") {
        mTransferHandler = &DriverOffloadStubImpl::handleApeTransfer;
    } else if (mState.format.encoding == "audio/mpeg") {
        mTransferHandler = &DriverOffloadStubImpl::handleMpegTransfer;
    } else if (mState.format.type == AudioFormatType::PCM) {
        mTransferHandler = &DriverOffloadStubImpl::handlePcmTransfer;
    }
}

::android::status_t DriverOffloadStubImpl::init(DriverCallbackInterface* callback) {
    RETURN_STATUS_IF_ERROR(DriverStubImpl::init(callback));
    if (!StreamOffloadStub::getSupportedEncodings().count(mState.format.encoding) &&
        mState.format.type != AudioFormatType::PCM) {
        LOG(ERROR) << __func__ << ": encoded format \"" << mState.format.toString()
                   << "\" is not supported";
        return ::android::NO_INIT;
    }
    mState.callback = callback;
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::drain(StreamDescriptor::DrainMode drainMode) {
    if (!mIsAsynchronous && drainMode != StreamDescriptor::DrainMode::DRAIN_ALL) {
        LOG(ERROR) << __func__ << ": unsupported drain mode: " << toString(drainMode);
        return ::android::INVALID_OPERATION;
    }
    RETURN_STATUS_IF_ERROR(DriverStubImpl::drain(drainMode));
    std::lock_guard l(mState.lock);
    if (!mState.clips.empty()) {
        int64_t trimmedUnits = mState.clips.trimCurrentFrames(mState.earlyNotifyFrames * 2);
        if (trimmedUnits == DspClipState::kError) {
            LOG(ERROR) << __func__ << ": trimming failed, clips: " << mState.clips.log();
            return ::android::INVALID_OPERATION;
        }
        mState.bufferFramesLeft = std::max<int64_t>(0, mState.bufferFramesLeft - trimmedUnits);
        if (drainMode == StreamDescriptor::DrainMode::DRAIN_ALL) {
            mState.bufferFramesLeft =
                    std::max<int64_t>(0, mState.bufferFramesLeft - mState.clips.eraseAllNext());
        }
    }
    if (drainMode == StreamDescriptor::DrainMode::DRAIN_EARLY_NOTIFY) {
        mNextTransferStartsNewClip = true;
    }
    mState.bufferNotifyFrames = DspSimulatorState::kSkipBufferNotifyFrames;
    mState.draining = drainMode;
    mState.isClipStateNotifySent = false;
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::flush() {
    RETURN_STATUS_IF_ERROR(DriverStubImpl::flush());
    if (mDspWorker) mDspWorker->pause();
    {
        std::lock_guard l(mState.lock);
        mState.clips.erase();
        mState.bufferFramesLeft = 0;
        mState.bufferNotifyFrames = DspSimulatorState::kSkipBufferNotifyFrames;
        mState.draining = StreamDescriptor::DrainMode::DRAIN_UNSPECIFIED;
        mState.isClipStateNotifySent = false;
        mPendingDelayFrames = 0;
        mPendingPaddingFrames = 0;
        mNextTransferStartsNewClip = true;
    }
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::pause() {
    RETURN_STATUS_IF_ERROR(DriverStubImpl::pause());
    if (mDspWorker) mDspWorker->pause();
    {
        std::lock_guard l(mState.lock);
        mState.bufferNotifyFrames = DspSimulatorState::kSkipBufferNotifyFrames;
    }
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::start() {
    RETURN_STATUS_IF_ERROR(DriverStubImpl::start());
    RETURN_STATUS_IF_ERROR(startWorkerIfNeeded());
    bool shouldResume;
    {
        std::lock_guard l(mState.lock);
        bool hasClips = !mState.clips.empty();
        bool isDraining = mState.draining != StreamDescriptor::DrainMode::DRAIN_UNSPECIFIED;
        // Allow notifications if resuming into a drain with an empty buffer.
        if (isDraining && !hasClips) {
            mState.isClipStateNotifySent = false;
        }
        // Allow buffer notifications when resuming transfer after a pause.
        mState.bufferNotifyFrames = (hasClips && !isDraining)
                                            ? mBufferNotifyFrames
                                            : DspSimulatorState::kSkipBufferNotifyFrames;
        shouldResume = hasClips || isDraining;
        LOG(DEBUG) << __func__ << ": " << mState.clips.log() << "; isDraining? " << isDraining
                   << ", shouldResume? " << shouldResume;
    }
    if (shouldResume && mDspWorker) {
        mDspWorker->resume();
    }
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::transfer(void* buffer, size_t frameCount,
                                                    size_t* actualFrameCount, int32_t* latencyMs) {
    if (mDspWorker) {
        // Calling 'transfer' just for checks.
        RETURN_STATUS_IF_ERROR(
                DriverStubImpl::transfer(buffer, frameCount, actualFrameCount, latencyMs));
        RETURN_STATUS_IF_ERROR(startWorkerIfNeeded());
    }
    {
        // Keep the lock during entire parsing sequence to avoid racing with the DSP thread.
        std::lock_guard l(mState.lock);

        if (mState.draining != StreamDescriptor::DrainMode::DRAIN_UNSPECIFIED) {
            if (!mState.isClipStateNotifySent) {
                // If a burst is received before clip notification is sent, drain is canceled.
                LOG(DEBUG) << __func__ << ": drain is canceled by a burst";
                mState.draining = StreamDescriptor::DrainMode::DRAIN_UNSPECIFIED;
                mNextTransferStartsNewClip = false;
                mPendingDelayFrames = 0;
                mPendingPaddingFrames = 0;
            }
        }
        if (mNextTransferStartsNewClip || mState.clips.empty()) {
            if (!mState.clips.addClip()) {
                LOG(ERROR) << __func__ << ": not ready for a new clip: " << mState.clips.log();
                return ::android::INVALID_OPERATION;
            }
            mState.clips.setLastMetadata(mPendingDelayFrames, mPendingPaddingFrames);
            mPendingDelayFrames = 0;
            mPendingPaddingFrames = 0;
            mNextTransferStartsNewClip = false;
        }

        // Simulate limited size hardware FIFO buffer for incoming compressed data.
        size_t availableCapacity = 0;
        {
            const int64_t bufferSizeFrames = static_cast<int64_t>(mBufferSizeFrames);
            if (bufferSizeFrames > mState.bufferFramesLeft) {
                availableCapacity = bufferSizeFrames - mState.bufferFramesLeft;
            }
        }
        size_t framesToProcess = std::min(frameCount, availableCapacity);
        LOG(VERBOSE) << __func__ << ": frameCount " << frameCount << ", framesToProcess "
                     << framesToProcess << ", availableCapacity " << availableCapacity;
        if (framesToProcess == 0) {
            *actualFrameCount = 0;
        } else if (mTransferHandler != nullptr) {
            const ::android::status_t status =
                    (this->*mTransferHandler)(buffer, framesToProcess, actualFrameCount);
            if (status != ::android::OK) {
                return status;
            }
        } else {
            LOG(FATAL) << __func__
                       << ": unsupported format for offload: " << mState.format.toString();
            *actualFrameCount = 0;
        }
        mState.bufferFramesLeft += *actualFrameCount;
        mState.bufferNotifyFrames = mBufferNotifyFrames;
    }
    if (mDspWorker) {
        mDspWorker->resume();
    } else {
        const int64_t nowNs = ::android::uptimeNanos();
        size_t frameCount = 0;
        if (mPreviousTransferNs != -1) {
            std::lock_guard l(mState.lock);
            frameCount = mState.simulatePlayback(mPreviousTransferNs, nowNs);
        }
        mPreviousTransferNs = nowNs;
        if (frameCount > 0) {
            size_t ignored;
            // Calling 'transfer' to sleep for the decompressed frames duration.
            RETURN_STATUS_IF_ERROR(
                    DriverStubImpl::transfer(buffer, frameCount, &ignored, latencyMs));
        } else {
            usleep(offload::PROCESSING_SLEEP_US);
        }
    }
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::flushFromFrame(FlushFromFrameAccuracy accuracy,
                                                          int32_t position,
                                                          int32_t* flushFromPosition) {
    LOG(DEBUG) << __func__ << ": accuracy=" << toString(accuracy) << ", position=" << position;
    if ((accuracy != FlushFromFrameAccuracy::BEST_EFFORT &&
         accuracy != FlushFromFrameAccuracy::EXACT) ||
        position < 0 || flushFromPosition == nullptr) {
        *flushFromPosition = position;
        LOG(ERROR) << __func__ << ": invalid parameters, accuracy= " << toString(accuracy)
                   << ", position=" << position
                   << ", suggestedPosition is null:" << (flushFromPosition == nullptr);
        return ::android::BAD_VALUE;
    }
    if (mState.format.type != AudioFormatType::PCM) {
        // Currently only support flushFromFrame for PCM offload.
        LOG(ERROR) << __func__ << ": invalid as format is " << mState.format.toString();
        return ::android::INVALID_OPERATION;
    }
    {
        std::lock_guard l(mState.lock);
        // Note: PCM offload operates strictly on a single clip (there is no clip transition).
        const int64_t requestedPosition = position + mState.lastReportedFrames;
        const int64_t safeFlushedPosition =
                mState.totalFramesPlayed +
                std::min((int64_t)mSafeMarginForFlushFromFrames, mState.clips.currentFrames());
        const int64_t totalWrittenFrames = mState.totalFramesPlayed + mState.clips.currentFrames();
        if (accuracy == FlushFromFrameAccuracy::BEST_EFFORT) {
            if (requestedPosition < safeFlushedPosition) {
                *flushFromPosition = safeFlushedPosition - mState.lastReportedFrames;
                int64_t unitsTrimmed = mState.clips.trimCurrentFrames(safeFlushedPosition -
                                                                      mState.totalFramesPlayed);
                mState.bufferFramesLeft =
                        std::max<int64_t>(0, mState.bufferFramesLeft - unitsTrimmed);
            } else if (requestedPosition > totalWrittenFrames) {
                *flushFromPosition = totalWrittenFrames - mState.lastReportedFrames;
            } else {
                *flushFromPosition = requestedPosition - mState.lastReportedFrames;
                int64_t unitsTrimmed = mState.clips.trimCurrentFrames(requestedPosition -
                                                                      mState.totalFramesPlayed);
                mState.bufferFramesLeft =
                        std::max<int64_t>(0, mState.bufferFramesLeft - unitsTrimmed);
            }
        } else {  // accuracy == FlushFromFrameAccuracy::EXACT
            if (requestedPosition < safeFlushedPosition || requestedPosition > totalWrittenFrames) {
                *flushFromPosition = safeFlushedPosition - mState.lastReportedFrames;
                return ::android::BAD_VALUE;
            } else {
                *flushFromPosition = requestedPosition - mState.lastReportedFrames;
                int64_t unitsTrimmed = mState.clips.trimCurrentFrames(requestedPosition -
                                                                      mState.totalFramesPlayed);
                mState.bufferFramesLeft =
                        std::max<int64_t>(0, mState.bufferFramesLeft - unitsTrimmed);
            }
        }
    }
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::handleApeTransfer(void* buffer, size_t frameCount,
                                                             size_t* actualFrameCount) {
    *actualFrameCount = frameCount;
    ApeHeader* apeHeader = nullptr;
    void* prevBuffer = buffer;
    // At most one header is expected in the buffer. When the client adds next clip, it
    // must first drain the previous one.
    buffer = findApeHeader(prevBuffer, frameCount * mFrameSizeBytes, &apeHeader);
    if (buffer != nullptr && apeHeader != nullptr) {
        const size_t headerSizeFrames =
                (static_cast<uint8_t*>(buffer) - static_cast<uint8_t*>(prevBuffer)) /
                mFrameSizeBytes;
        if (headerSizeFrames != 0) {
            if (!mState.clips.addChunk(headerSizeFrames, 0)) {
                LOG(ERROR) << __func__
                           << ": not ready for the next clip, clips: " << mState.clips.log();
                return ::android::BAD_VALUE;
            }
        }
        frameCount -= headerSizeFrames;
        const int64_t clipDurationFrames = getApeClipDurationFrames(apeHeader);
        const int32_t clipSampleRate = apeHeader->sampleRate;
        LOG(DEBUG) << __func__ << ": found APE clip of " << clipDurationFrames << " frames, "
                   << "sample rate: " << clipSampleRate;
        if (clipSampleRate == mState.sampleRate) {
            // We start with frameCount, but it gets increased with following transfers.
            if (!mState.clips.addChunk(frameCount, clipDurationFrames)) {
                LOG(ERROR) << __func__
                           << ": not ready for the next clip, clips: " << mState.clips.log();
                return ::android::INVALID_OPERATION;
            }
        } else {
            LOG(ERROR) << __func__ << ": clip sample rate " << clipSampleRate
                       << " does not match stream sample rate " << mState.sampleRate;
            return ::android::BAD_VALUE;
        }
    } else {
        // A regular buffer, just add up its frameCount to the last chunk's sourceCount.
        if (mState.clips.updateLastSourceCount(frameCount) == DspClipState::kError) {
            LOG(ERROR) << __func__ << ": not ready for data, clips: " << mState.clips.log();
            return ::android::INVALID_OPERATION;
        }
    }
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::handleMpegTransfer(void* buffer, size_t frameCount,
                                                              size_t* actualFrameCount) {
    const size_t bufferSizeBytes = frameCount * mFrameSizeBytes;
    const uint8_t* currentPtr = static_cast<const uint8_t*>(buffer);
    const uint8_t* const endPtr = currentPtr + bufferSizeBytes;
    const uint8_t* const beginPtr = currentPtr;

    if (mMpegFrameState.bytesPending > 0) {
        size_t processBytes =
                std::min(mMpegFrameState.bytesPending, static_cast<size_t>(endPtr - currentPtr));
        currentPtr += processBytes;
        mMpegFrameState.bytesPending -= processBytes;
        size_t processUnits = processBytes / mFrameSizeBytes;

        if (mMpegFrameState.isAudioFrame) {
            if (mMpegFrameState.totalFrameLengthBytes > 0) {
                const int64_t processedFrames = mMpegFrameState.frameSize * (int64_t)processBytes /
                                                mMpegFrameState.totalFrameLengthBytes;
                if (!mState.clips.addChunk(processUnits, processedFrames)) {
                    LOG(ERROR) << __func__ << ": not ready for data, clips: " << mState.clips.log();
                    return ::android::INVALID_OPERATION;
                }
            }
        } else {
            if (!mState.clips.addChunk(processUnits, 0)) {
                return ::android::INVALID_OPERATION;
            }
        }
    }

    while (currentPtr < endPtr) {
        const uint8_t* const frameBeginning = currentPtr;
        std::optional<MpegFrame> frameOpt = findMpegFrame(&currentPtr, endPtr);
        if (!frameOpt.has_value()) {
            mMpegFrameState.bytesPending = 0;
            break;
        }
        const MpegFrame& frame = frameOpt.value();
        LOG(VERBOSE) << __func__ << ": Found at offset " << frameBeginning - beginPtr << " "
                     << frame;
        mMpegFrameState.isAudioFrame = !(frame.isID3v2 || frame.isID3v1);

        size_t bytesInThisBuffer = currentPtr - frameBeginning;
        size_t unitsInThisBuffer = bytesInThisBuffer / mFrameSizeBytes;
        if (!frame.isID3v1 && !frame.isID3v2) {
            if (frame.sampleRate != 0 && frame.sampleRate != mState.sampleRate) {
                LOG(ERROR) << __func__ << ": clip sample rate " << frame.sampleRate
                           << " does not match stream sample rate " << mState.sampleRate;
                return ::android::BAD_VALUE;
            }

            if (frame.frameLengthBytes > 0) {
                const int64_t processedFrames =
                        frame.frameSize * (int64_t)bytesInThisBuffer / frame.frameLengthBytes;
                if (!mState.clips.addChunk(unitsInThisBuffer, processedFrames)) {
                    LOG(ERROR) << __func__ << ": not ready for data, clips: " << mState.clips.log();
                    return ::android::INVALID_OPERATION;
                }
            }
        } else {
            if (!mState.clips.addChunk(unitsInThisBuffer, 0)) {
                return ::android::INVALID_OPERATION;
            }
        }
        if (currentPtr == endPtr) {
            mMpegFrameState.bytesPending = frame.bytesPending;
            mMpegFrameState.frameSize = frame.frameSize;
            mMpegFrameState.totalFrameLengthBytes = frame.frameLengthBytes;
            break;
        }
    }
    *actualFrameCount = static_cast<size_t>(currentPtr - beginPtr) / mFrameSizeBytes;
    LOG(DEBUG) << __func__ << ": clips: " << mState.clips.log()
               << ", bytes pending: " << mMpegFrameState.bytesPending;
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::handlePcmTransfer(void* /*buffer*/, size_t frameCount,
                                                             size_t* actualFrameCount) {
    *actualFrameCount = frameCount;
    if (!mState.clips.addChunk(frameCount, frameCount)) {
        LOG(ERROR) << __func__ << ": not ready for data, clips: " << mState.clips.log();
        return ::android::INVALID_OPERATION;
    }
    return ::android::OK;
}

void DriverOffloadStubImpl::shutdown() {
    LOG(DEBUG) << __func__ << ": stopping the DSP simulator worker";
    if (mDspWorker) mDspWorker->stop();
    DriverStubImpl::shutdown();
}

::android::status_t DriverOffloadStubImpl::startWorkerIfNeeded() {
    if (!mDspWorkerStarted && mDspWorker) {
        // This is an "audio service thread," must have elevated priority.
        if (!mDspWorker->start("dsp_sim", ANDROID_PRIORITY_URGENT_AUDIO)) {
            return ::android::NO_INIT;
        }
        mDspWorkerStarted = true;
    }
    return ::android::OK;
}

::android::status_t DriverOffloadStubImpl::refinePosition(StreamDescriptor::Position* position) {
    std::lock_guard l(mState.lock);
    position->frames = mState.totalFramesPlayed;
    return ::android::OK;
}

void DriverOffloadStubImpl::updateOffloadMetadata(const AudioOffloadMetadata& offloadMetadata) {
    LOG(DEBUG) << __func__ << ": " << offloadMetadata.toString();
    std::lock_guard l(mState.lock);
    // Note: averageBitRatePerSecond is not stored here because the simulator
    // calculates the bit rate from the actual decoded data chunks.
    if (!mState.clips.empty() && !mNextTransferStartsNewClip) {
        mState.clips.setLastMetadata(offloadMetadata.delayFrames, offloadMetadata.paddingFrames);
    } else {
        mPendingDelayFrames = offloadMetadata.delayFrames;
        mPendingPaddingFrames = offloadMetadata.paddingFrames;
    }
}

// static
const std::set<std::string>& StreamOffloadStub::getSupportedEncodings() {
    static const std::set<std::string> kSupportedEncodings = {
            "audio/x-ape",
            "audio/mpeg",
    };
    return kSupportedEncodings;
}

StreamOffloadStub::StreamOffloadStub(StreamContext* context, const Metadata& metadata,
                                     const AudioOffloadInfo& offloadInfo)
    : StreamCommonImpl(context, metadata), DriverOffloadStubImpl(getContext(), offloadInfo) {}

StreamOffloadStub::~StreamOffloadStub() {
    cleanupWorker();
}

StreamOutOffloadStub::StreamOutOffloadStub(StreamContext&& context,
                                           const SourceMetadata& sourceMetadata,
                                           const std::optional<AudioOffloadInfo>& offloadInfo)
    : StreamOut(std::move(context), offloadInfo),
      StreamOffloadStub(&mContextInstance, sourceMetadata, offloadInfo.value()) {}

ndk::ScopedAStatus StreamOutOffloadStub::updateOffloadMetadata(
        const AudioOffloadMetadata& in_offloadMetadata) {
    RETURN_STATUS_IF_ERROR(StreamOut::updateOffloadMetadata(in_offloadMetadata));
    DriverOffloadStubImpl::updateOffloadMetadata(in_offloadMetadata);
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::audio::core
