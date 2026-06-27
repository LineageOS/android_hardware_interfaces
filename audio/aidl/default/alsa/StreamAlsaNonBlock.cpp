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

#include <cmath>

#include <media/AidlConversionCppNdk.h>

#include "core-impl/StreamAlsaNonBlock.h"

using aidl::android::hardware::audio::common::durationNanosFromFrameCount;
using aidl::android::hardware::audio::common::getChannelCount;

namespace aidl::android::hardware::audio::core {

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
      mExitRequestFd(::eventfd(0, EFD_NONBLOCK)) {}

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

::android::status_t StreamAlsaNonBlock::standby() {
    for (const auto& proxy : mAlsaDeviceProxies) {
        proxy_stop(proxy.get());
    }
    mAlsaDeviceProxies.clear();
    return ::android::OK;
}

::android::status_t StreamAlsaNonBlock::start() {
    LOG(DEBUG) << __func__;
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

::android::status_t StreamAlsaNonBlock::transfer(void* buffer, size_t frameCount,
                                                 size_t* actualFrameCount, int32_t* latencyMs) {
    if (mAlsaDeviceProxies.empty()) {
        LOG(FATAL) << __func__ << ": no opened devices";
        return ::android::NO_INIT;
    }
    if (mAlsaDeviceProxies.size() != 1) {
        LOG(FATAL) << __func__ << ": only supports a single input/output device";
        return ::android::NO_INIT;
    }
    if (!mIsInput) {
        alsa::applyGain(buffer, mGain, frameCount * mFrameSizeBytes, mConfig->format,
                        mConfig->channels);
    }
    size_t framesTransferred = 0;
    bool exitRequested = false;
    alsa::DeviceProxy& proxy = mAlsaDeviceProxies[0];
    struct pcm* pcm = proxy.get()->pcm;
    struct pollfd fds[] = {
            {.fd = ::pcm_get_poll_fd(pcm),
             .events = static_cast<short>(mIsInput ? POLLIN : POLLOUT),
             .revents = 0},
            {.fd = mExitRequestFd.get(), .events = POLLIN, .revents = 0},
    };
    const int64_t deadlineNs =
            ::android::uptimeNanos() + durationNanosFromFrameCount(frameCount, mSampleRate);
    bool deadlineExceeded = false;
    while (framesTransferred < frameCount && !exitRequested) {
        if (::android::uptimeNanos() >= deadlineNs) {
            deadlineExceeded = true;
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
            const int timeoutMs = std::max(static_cast<int>(std::ceil(durationNanos * 1e-6)), 1);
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
                eventfd_t val;
                ::eventfd_read(mExitRequestFd.get(), &val);  // Consume the signal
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
    if (!exitRequested && framesTransferred < frameCount) {
        size_t framesMissing = frameCount - framesTransferred;
        *actualFrameCount = frameCount;
        if (mIsInput) {
            LOG(WARNING) << __func__ << ": incomplete data received, inserting " << framesMissing
                         << " frames of silence; timed out? " << deadlineExceeded;
            memset(static_cast<char*>(buffer) + framesTransferred * mFrameSizeBytes, 0,
                   framesMissing * mFrameSizeBytes);
        } else {
            LOG(WARNING) << __func__ << ": incomplete data written, lost " << framesMissing
                         << " frames; timed out? " << deadlineExceeded;
        }
        if (int64_t sleepTimeNs = deadlineNs - ::android::uptimeNanos(); sleepTimeNs > 0) {
            const int64_t usecPerNano = 1000;
            usleep(sleepTimeNs / usecPerNano);
        }
    } else {
        *actualFrameCount = framesTransferred;
    }
    *latencyMs = proxy_get_latency(proxy.get());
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
