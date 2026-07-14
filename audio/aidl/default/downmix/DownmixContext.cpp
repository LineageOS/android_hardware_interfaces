/*
 * Copyright (C) 2022 The Android Open Source Project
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

#define LOG_TAG "AHAL_DownmixContext"

#include <android-base/logging.h>
#include <media/AidlConversionCppNdk.h>
#include <system/audio.h>

#include "DownmixContext.h"

using aidl::android::hardware::audio::common::getChannelCount;
using aidl::android::hardware::audio::effect::IEffect;
using aidl::android::media::audio::common::AudioChannelLayout;
using aidl::android::media::audio::common::AudioConfig;

namespace aidl::android::hardware::audio::effect {

namespace {

inline bool isChannelMaskValid(const AudioChannelLayout& channelMask) {
    if (channelMask.getTag() == AudioChannelLayout::layoutMask) {
        int chMask = channelMask.get<AudioChannelLayout::layoutMask>();
        // check against unsupported channels (up to FCC_26)
        constexpr uint32_t MAXIMUM_CHANNEL_MASK = AudioChannelLayout::LAYOUT_22POINT2 |
                                                  AudioChannelLayout::CHANNEL_FRONT_WIDE_LEFT |
                                                  AudioChannelLayout::CHANNEL_FRONT_WIDE_RIGHT;
        if (chMask & ~MAXIMUM_CHANNEL_MASK) {
            LOG(ERROR) << "Unsupported channels in " << (chMask & ~MAXIMUM_CHANNEL_MASK);
            return false;
        }
        return true;
    } else if (channelMask.getTag() == AudioChannelLayout::acnMask) {
        auto legacyMask = ::aidl::android::aidl2legacy_AudioChannelLayout_audio_channel_mask_t(
                channelMask, false /* isInput */);
        if (!legacyMask.ok()) {
            LOG(ERROR) << "Invalid ACN channel mask " << channelMask.toString();
            return false;
        }
        return audio_acn_channel_mask_is_supported(legacyMask.value());
    }
    return false;
}

inline bool isStereoChannelMask(const AudioChannelLayout& channelMask) {
    if (channelMask.getTag() != AudioChannelLayout::layoutMask) return false;

    return channelMask.get<AudioChannelLayout::layoutMask>() == AudioChannelLayout::LAYOUT_STEREO;
}

}  // namespace

// static
bool DownmixContext::validateCommonConfig(const Parameter::Common& common) {
    const AudioConfig& input = common.input;
    const AudioConfig& output = common.output;
    if (input.base.sampleRate != output.base.sampleRate) {
        LOG(ERROR) << __func__ << ": SRC not supported, input: " << input.toString()
                   << " output: " << output.toString();
        return false;
    }

    const bool outputIsStereo = isStereoChannelMask(output.base.channelMask);
    const bool outputIsAcn = output.base.channelMask.getTag() == AudioChannelLayout::acnMask;

    if (!outputIsStereo && !outputIsAcn) {
        LOG(ERROR) << __func__ << ": output should be stereo or ACN, not "
                   << output.base.channelMask.toString();
        return false;
    }
    if (outputIsAcn && input.base.channelMask.getTag() != AudioChannelLayout::acnMask) {
        LOG(ERROR) << __func__
                   << ": output is ACN but input is not ACN: " << input.base.channelMask.toString();
        return false;
    }
    if (outputIsStereo && input.base.channelMask.getTag() == AudioChannelLayout::acnMask) {
        LOG(ERROR) << __func__ << ": ACN to Stereo downmix not supported yet";
        return false;
    }
    if (!isChannelMaskValid(input.base.channelMask)) {
        LOG(ERROR) << __func__ << ": invalid input channel, " << input.base.channelMask.toString();
        return false;
    }
    if (outputIsAcn && !isChannelMaskValid(output.base.channelMask)) {
        LOG(ERROR) << __func__ << ": invalid output channel, "
                   << output.base.channelMask.toString();
        return false;
    }
    return true;
}

DownmixContext::DownmixContext(int statusDepth, const Parameter::Common& common)
    : EffectContext(statusDepth, common) {
    mState = DOWNMIX_STATE_UNINITIALIZED;
}

DownmixContext::~DownmixContext() {
    mState = DOWNMIX_STATE_UNINITIALIZED;
}

RetCode DownmixContext::enable() {
    if (mState != DOWNMIX_STATE_INITIALIZED) {
        return RetCode::ERROR_EFFECT_LIB_ERROR;
    }
    mState = DOWNMIX_STATE_ACTIVE;
    return RetCode::SUCCESS;
}

RetCode DownmixContext::disable() {
    if (mState != DOWNMIX_STATE_ACTIVE) {
        return RetCode::ERROR_EFFECT_LIB_ERROR;
    }
    mState = DOWNMIX_STATE_INITIALIZED;
    return RetCode::SUCCESS;
}

RetCode DownmixContext::setCommon(const Parameter::Common& common) {
    if (!validateCommonConfig(common)) {
        return RetCode::ERROR_ILLEGAL_PARAMETER;
    }
    if (auto ret = EffectContext::setCommon(common); ret != RetCode::SUCCESS) {
        return ret;
    }

    auto aidlInputMask = common.input.base.channelMask;
    auto aidlOutputMask = common.output.base.channelMask;

    auto legacyInputMask = ::aidl::android::aidl2legacy_AudioChannelLayout_audio_channel_mask_t(
            aidlInputMask, false /* isInput */);
    auto legacyOutputMask = ::aidl::android::aidl2legacy_AudioChannelLayout_audio_channel_mask_t(
            aidlOutputMask, false /* isInput */);

    if (!legacyInputMask.ok() || !legacyOutputMask.ok()) {
        LOG(ERROR) << __func__ << ": failed to convert channel masks";
        return RetCode::ERROR_ILLEGAL_PARAMETER;
    }

    mChannelMix = ::android::audio_utils::channels::IChannelMix::create(legacyOutputMask.value());
    if (!mChannelMix) {
        LOG(ERROR) << __func__ << ": failed to create ChannelMix for output "
                   << aidlOutputMask.toString();
        return RetCode::ERROR_ILLEGAL_PARAMETER;
    }

    if (!mChannelMix->setInputChannelMask(legacyInputMask.value())) {
        LOG(ERROR) << __func__ << ": failed to set input channel mask " << aidlInputMask.toString();
        return RetCode::ERROR_ILLEGAL_PARAMETER;
    }

    mChMask = aidlInputMask;
    mState = DOWNMIX_STATE_INITIALIZED;

    return RetCode::SUCCESS;
}

IEffect::Status DownmixContext::downmixProcess(float* in, float* out, int samples) {
    IEffect::Status status = {EX_ILLEGAL_ARGUMENT, 0, 0};

    if (in == nullptr || out == nullptr ||
        getCommon().input.frameCount != getCommon().output.frameCount || getInputFrameSize() == 0) {
        return status;
    }

    status = {EX_ILLEGAL_STATE, 0, 0};
    if (mState == DOWNMIX_STATE_UNINITIALIZED) {
        LOG(ERROR) << __func__ << "Trying to use an uninitialized downmixer";
        return status;
    } else if (mState == DOWNMIX_STATE_INITIALIZED) {
        LOG(ERROR) << __func__ << "Trying to use a non-configured downmixer";
        return status;
    }

    const int frames = samples * sizeof(float) / getInputFrameSize();
    const bool inPlaceUpmix = (in == out) && (mInputChannelCount < mOutputChannelCount);

    const bool isAcn = mChMask.getTag() == AudioChannelLayout::acnMask;
    if (mType == Downmix::Type::STRIP && !isAcn) {
        if (inPlaceUpmix) {
            int activeFrames = frames;
            size_t copyOrStripChannels = std::min(mInputChannelCount, mOutputChannelCount);
            in += (frames - 1) * mInputChannelCount;
            out += (frames - 1) * mOutputChannelCount;
            while (activeFrames) {
                for (size_t i = mOutputChannelCount; i > 0; --i) {
                    size_t idx = i - 1;
                    out[idx] = (idx < copyOrStripChannels) ? in[idx] : 0.f;
                }
                in -= mInputChannelCount;
                out -= mOutputChannelCount;
                activeFrames--;
            }
        } else {
            int activeFrames = frames;
            size_t copyOrStripChannels = std::min(mInputChannelCount, mOutputChannelCount);
            while (activeFrames) {
                for (size_t i = 0; i < mOutputChannelCount; ++i) {
                    out[i] = (i < copyOrStripChannels) ? in[i] : 0.f;
                }
                in += mInputChannelCount;
                out += mOutputChannelCount;
                activeFrames--;
            }
        }
    } else {
        if (!mChannelMix->process(in, out, frames, false /* accumulate */)) {
            LOG(ERROR) << "ChannelMix process failed";
            return status;
        }
    }
    int producedSamples = frames * mOutputChannelCount;
    return {STATUS_OK, samples, producedSamples};
}

}  // namespace aidl::android::hardware::audio::effect
