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

#define LOG_TAG "AHAL_StreamAlsaNonBlock"
#include <Log.h>

#include <algorithm>
#include <chrono>
#include <thread>

#include <audio_utils/clock.h>
#include <media/AidlConversionCppNdk.h>

#include "core-impl/StreamAlsaNonBlock.h"

using namespace std::chrono_literals;

using aidl::android::hardware::audio::common::durationNanosFromFrameCount;
using aidl::android::hardware::audio::common::getChannelCount;

namespace aidl::android::hardware::audio::core {

static constexpr auto kWatchdogMargin = 50ms;

// static
std::optional<struct pcm_config> StreamAlsaNonBlock::generatePcmConfig(StreamContext* context,
                                                                       const Metadata& metadata) {
    const bool kIsInput = isInput(metadata);
    auto config = alsa::getPcmConfig(*context, kIsInput);
    if (!config) return config;
    config->period_size = context->getBufferSizeInFrames();
    config->period_count = 2;
    if (!kIsInput) {
        // Prevent kernel stalls from XRUN recovery: disable the stop threshold
        // and rely on the ALSA driver to automatically insert silence on underrun.
        // This prevents the stream from entering SNDRV_PCM_STATE_XRUN and the need to
        // call to pcm_prepare which may get stuck or fail.
        config->start_threshold = config->period_size;
        config->stop_threshold = ~(0U);  // Prevent kernel stalls from XRUN recovery
        config->silence_threshold = 0;
        config->silence_size = ~(0U);
    } else {
        config->start_threshold = 0;
        config->stop_threshold = 0;
    }
    return config;
}

StreamAlsaNonBlock::StreamAlsaNonBlock(StreamContext* context, const Metadata& metadata,
                                       int readWriteRetries)
    : StreamAlsaBase(context, metadata, readWriteRetries, generatePcmConfig(context, metadata)),
      mExitRequestFd(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {}

StreamAlsaNonBlock::~StreamAlsaNonBlock() {
    cleanupWorker();
}

::android::status_t StreamAlsaNonBlock::init(DriverCallbackInterface* callback) {
    RETURN_STATUS_IF_ERROR(StreamAlsaBase::init(callback));
    if (!mExitRequestFd.ok()) {
        LOG(ERROR) << __func__ << ": exit request fd is not ok";
        return ::android::NO_INIT;
    }
    return ::android::OK;
}

int64_t StreamAlsaNonBlock::getPipelineLatencyFrames() const {
    const size_t bufferFrames = mConfig.has_value() ? (mConfig->period_size * mConfig->period_count)
                                                    : mBufferSizeFrames;
    return static_cast<int64_t>(bufferFrames);
}

::android::status_t StreamAlsaNonBlock::standby() {
    for (const auto& proxy : mAlsaDeviceProxies) {
        proxy_stop(proxy.get());
    }
    mAlsaDeviceProxies.clear();
    mIsFailed = false;
    mStartTimeNs = 0;
    mPacedFrames = 0;
    return ::android::OK;
}

::android::status_t StreamAlsaNonBlock::start() {
    LOG(DEBUG) << __func__;
    mStartTimeNs = 0;
    mPacedFrames = 0;
    if (!mAlsaDeviceProxies.empty()) {
        // This is a resume after a pause.
        return ::android::OK;
    }

    if (::android::status_t status = openDeviceProxies(&mAlsaDeviceProxies);
        status != ::android::OK) {
        return status;
    }

    for (const auto& proxy : mAlsaDeviceProxies) {
        if ((proxy.getProfile()->flags & PCM_NONBLOCK) == 0) {
            LOG(ERROR) << __func__ << ": device proxy was not opened in non-blocking mode";
            return ::android::NO_INIT;
        }
        if (int err = ::pcm_prepare(proxy.get()->pcm); err < 0) {
            LOG(ERROR) << __func__ << ": pcm_prepare failed: " << err;
            return ::android::NO_INIT;
        }
    }
    return ::android::OK;
}

::android::status_t StreamAlsaNonBlock::pause() {
    // Reset pacing timestamps for continuous transfer intervals;
    // mIsFailed is only cleared in standby() when hardware resources are released.
    mStartTimeNs = 0;
    mPacedFrames = 0;
    return StreamAlsaBase::pause();
}

::android::status_t StreamAlsaNonBlock::flush() {
    // Reset pacing timestamps for continuous transfer intervals;
    // mIsFailed is only cleared in standby() when hardware resources are released.
    mStartTimeNs = 0;
    mPacedFrames = 0;
    return StreamAlsaBase::flush();
}

::android::status_t StreamAlsaNonBlock::transfer(void* buffer, size_t frameCount,
                                                 size_t* actualFrameCount, int32_t* latencyMs) {
    if (mAlsaDeviceProxies.empty()) {
        LOG(ERROR) << __func__ << ": no opened devices";
        return ::android::NO_INIT;
    }
    if (mAlsaDeviceProxies.size() != 1) {
        LOG(ERROR) << __func__ << ": only supports a single input/output device";
        return ::android::NO_INIT;
    }

    if (!mIsInput) {
        alsa::applyGain(buffer, mGain, frameCount * mFrameSizeBytes, mConfig->format,
                        mConfig->channels);
    }

    if (getSimulateHwFailures()) {
        mIsFailed = true;
    }

    alsa::DeviceProxy& proxy = mAlsaDeviceProxies[0];
    struct pcm* pcm = proxy.get()->pcm;
    struct pollfd fds[] = {
            {.fd = ::pcm_get_poll_fd(pcm),
             .events = static_cast<short>(mIsInput ? POLLIN : POLLOUT),
             .revents = 0},
            {.fd = mExitRequestFd.get(), .events = POLLIN, .revents = 0},
    };

    const int64_t burstDurationNs = durationNanosFromFrameCount(frameCount, mSampleRate);
    const int64_t watchdogMarginNs =
            std::chrono::duration_cast<std::chrono::nanoseconds>(kWatchdogMargin).count();
    const int64_t watchdogDeadlineNs =
            ::android::uptimeNanos() + burstDurationNs + watchdogMarginNs;

    size_t framesTransferred = 0;
    bool exitRequested = false;

    while (!mIsFailed && framesTransferred < frameCount && !exitRequested) {
        if (::android::uptimeNanos() >= watchdogDeadlineNs) {
            break;
        }
        if (::poll(&fds[1], 1, 0) > 0 && (fds[1].revents & POLLIN)) {
            LOG(INFO) << __func__ << ": exit request received";
            exitRequested = true;
            break;
        }

        int framesOrError = 0;
        char* bufferPtr = static_cast<char*>(buffer) + (framesTransferred * mFrameSizeBytes);
        size_t framesRemaining = frameCount - framesTransferred;
        if (mIsInput) {
            framesOrError = ::pcm_readi(pcm, bufferPtr, framesRemaining);
        } else {
            framesOrError = ::pcm_writei(pcm, bufferPtr, framesRemaining);
        }

        if (framesOrError > 0) {
            framesTransferred += framesOrError;
            proxy.get()->transferred += framesOrError;
        } else if (framesOrError == -EAGAIN || (framesOrError == -1 && errno == EAGAIN)) {
            // ALSA driver buffer is full/empty, simulate blocking using poll
            fds[0].revents = 0;
            fds[1].revents = 0;
            // A timeout of '0' causes 'poll' to return immediately regardless of fds state.
            const int64_t durationNanos = durationNanosFromFrameCount(framesRemaining, mSampleRate);
            const int timeoutMs =
                    std::max(static_cast<int>((durationNanos + 999'999LL) / 1'000'000LL), 1);
            int pollRet = ::poll(fds, std::size(fds), timeoutMs);
            if (pollRet == 0) continue;  // Timeout
            if (pollRet < 0) {
                if (errno == EINTR) continue;
                LOG(ERROR) << __func__ << ": poll failed: " << strerror(errno);
                break;
            }
            if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                LOG(ERROR) << __func__ << ": poll error on ALSA fd: " << ::pcm_get_error(pcm);
                break;
            }
            if (fds[1].revents & POLLIN) {
                LOG(INFO) << __func__ << ": exit request received";
                exitRequested = true;
                break;
            }
        } else if (framesOrError == -EPIPE || (framesOrError == -1 && errno == EPIPE)) {
            LOG(WARNING) << __func__ << ": XRUN (" << (mIsInput ? "overrun" : "underrun") << ")";
            if (mIsInput) {  // Not needed for output, see 'generatePcmConfig'
                ::pcm_prepare(pcm);
            }
        } else {
            LOG(ERROR) << __func__ << ": ALSA error: " << ::pcm_get_error(pcm);
            break;
        }
    }

    if (framesTransferred < frameCount && !exitRequested) {
        mIsFailed = true;
        if (mIsInput) {
            memset(static_cast<char*>(buffer) + framesTransferred * mFrameSizeBytes, 0,
                   (frameCount - framesTransferred) * mFrameSizeBytes);
        }
        if (mStartTimeNs == 0) {
            mStartTimeNs = ::android::uptimeNanos();
            mPacedFrames = 0;
        }
        mPacedFrames += (frameCount - framesTransferred);
        const int64_t targetNs =
                mStartTimeNs + durationNanosFromFrameCount(mPacedFrames, mSampleRate);
        const int64_t sleepNs = targetNs - ::android::uptimeNanos();
        if (sleepNs > 0) {
            struct pollfd pfd = {.fd = mExitRequestFd.get(), .events = POLLIN, .revents = 0};
            const int timeoutMs =
                    std::max(static_cast<int>((sleepNs + 999'999LL) / 1'000'000LL), 1);
            int ret = ::poll(&pfd, 1, timeoutMs);
            if (ret > 0 && (pfd.revents & POLLIN)) {
                LOG(INFO) << __func__ << ": exit request received";
                exitRequested = true;
            }
        }
    }

    *actualFrameCount = exitRequested ? framesTransferred : frameCount;
    *latencyMs = proxy_get_latency(proxy.get());
    return ::android::OK;
}

::android::status_t StreamAlsaNonBlock::refinePosition(StreamDescriptor::Position* position) {
    if (mAlsaDeviceProxies.empty()) return ::android::NO_INIT;

    if (!mIsFailed) {
        if (StreamAlsaBase::refinePosition(position) == ::android::OK) {
            mLastReportedFrames = position->frames;
            return ::android::OK;
        }
        mIsFailed = true;
    }

    const int64_t latencyFrames = mIsInput ? 0 : getPipelineLatencyFrames();
    position->frames = std::max<int64_t>(mLastReportedFrames, position->frames - latencyFrames);
    mLastReportedFrames = position->frames;
    position->timeNs = ::android::uptimeNanos();
    return ::android::OK;
}

void StreamAlsaNonBlock::shutdown() {
    LOG(DEBUG) << __func__;
    (void)standby();
}

ndk::ScopedAStatus StreamAlsaNonBlock::prepareToClose() {
    LOG(DEBUG) << __func__ << ": signaling exit request";
    uint64_t val = 1;
    ::write(mExitRequestFd.get(), &val, sizeof(val));
    return StreamAlsaBase::prepareToClose();
}

}  // namespace aidl::android::hardware::audio::core
