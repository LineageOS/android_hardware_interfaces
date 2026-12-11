/*
 * Copyright (C) 2023 The Android Open Source Project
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

#define LOG_TAG "AHAL_StreamPrimary"

#include <cstdio>

#include <Log.h>
#include <android-base/parseint.h>
#include <android-base/properties.h>
#include <audio_utils/clock.h>
#include <error/Result.h>
#include <error/expected_utils.h>
#include <tinyalsa/asoundlib.h>
#include <android-base/unique_fd.h>
#include <algorithm>
#include <array>
#include <fcntl.h>
#include <sound/asound.h>
#include <sys/ioctl.h>

#include "core-impl/StreamPrimary.h"

using aidl::android::hardware::audio::common::SinkMetadata;
using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::media::audio::common::AudioChannelLayout;
using aidl::android::media::audio::common::AudioDevice;
using aidl::android::media::audio::common::AudioFormatType;
using aidl::android::media::audio::common::AudioFormatDescription;
using aidl::android::media::audio::common::AudioProfile;
using aidl::android::media::audio::common::PcmType;
using aidl::android::media::audio::common::AudioDeviceAddress;
using aidl::android::media::audio::common::AudioDeviceDescription;
using aidl::android::media::audio::common::AudioDeviceType;
using aidl::android::media::audio::common::AudioOffloadInfo;
using aidl::android::media::audio::common::MicrophoneInfo;
using android::base::GetBoolProperty;

namespace aidl::android::hardware::audio::core {

namespace {

// HDA HDMI codecs expose an "HDMI/DP,pcm=N Jack" control for each output,
// set while a sink is attached to it.
std::optional<std::pair<int, int>> findConnectedHdmiPcm() {
    constexpr int kMaxCards = 8;
    for (int card = 0; card < kMaxCards; card++) {
        struct mixer* mixer = mixer_open(card);
        if (mixer == nullptr) continue;
        std::optional<std::pair<int, int>> found;
        for (unsigned int i = 0; i < mixer_get_num_ctls(mixer) && !found; i++) {
            struct mixer_ctl* ctl = mixer_get_ctl(mixer, i);
            int pcm;
            if (sscanf(mixer_ctl_get_name(ctl), "HDMI/DP,pcm=%d Jack", &pcm) == 1 &&
                mixer_ctl_get_value(ctl, 0) == 1) {
                found = std::make_pair(card, pcm);
            }
        }
        mixer_close(mixer);
        if (found) return found;
    }
    return std::nullopt;
}

// HDA publishes the sink ELD as a per-PCM ALSA control. Only enable
// surround channels when both the LPCM SAD and speaker allocation agree.
struct HdmiCaps {
    int channels = 2;
    std::vector<AudioProfile> bitstream;
    std::vector<int> carrierRates;
};

HdmiCaps getHdmiCaps(int card, int pcm) {
    const std::string path = "/dev/snd/controlC" + std::to_string(card);
    ::android::base::unique_fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (!fd.ok()) return {};
    struct snd_ctl_elem_info info {};
    info.id.iface = SNDRV_CTL_ELEM_IFACE_PCM;
    info.id.device = pcm;
    memcpy(info.id.name, "ELD", sizeof("ELD"));
    if (ioctl(fd.get(), SNDRV_CTL_IOCTL_ELEM_INFO, &info) ||
        info.type != SNDRV_CTL_ELEM_TYPE_BYTES || info.count < 20) return {};
    struct snd_ctl_elem_value value {};
    value.id = info.id;
    if (ioctl(fd.get(), SNDRV_CTL_IOCTL_ELEM_READ, &value)) return {};
    const auto* eld = value.value.bytes.data;
    const size_t size = std::min<size_t>(info.count, sizeof(value.value.bytes.data));
    const size_t sadOffset = 20 + (eld[4] & 0x1f);
    const size_t sadCount = eld[5] >> 4;
    if (sadOffset + 3 * sadCount > size) return {};
    const uint8_t speakers = eld[7];
    HdmiCaps caps;
    for (size_t i = 0; i < sadCount; ++i) {
        const uint8_t* sad = &eld[sadOffset + 3 * i];
        const int type = (sad[0] >> 3) & 0xf;
        const int channels = (sad[0] & 7) + 1;
        if (type == 1) {
            if ((sad[1] & 4) && (sad[2] & 1)) caps.channels = std::max(caps.channels, channels);
            continue;
        }
        const char* mime = type == 2 ? "audio/ac3" : type == 7 ? "audio/vnd.dts"
                                    : type == 10 ? "audio/eac3" : nullptr;
        if (!mime) continue;
        const int multiplier = type == 10 ? 4 : 1;
        AudioProfile profile;
        profile.format = {.type = AudioFormatType::NON_PCM, .pcm = PcmType::UINT_8_BIT,
                          .encoding = mime};
        constexpr std::array rates = {32000, 44100, 48000};
        for (size_t bit = 0; bit < rates.size(); ++bit) {
            if ((type != 10 || bit != 0) && (sad[1] & (1 << bit))) {
                profile.sampleRates.push_back(rates[bit]);
                caps.carrierRates.push_back(rates[bit] * multiplier);
            }
        }
        if (profile.sampleRates.empty()) continue;
        profile.channelMasks.push_back(AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                AudioChannelLayout::LAYOUT_STEREO));
        if (channels >= 6) {
            profile.channelMasks.push_back(AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                    AudioChannelLayout::LAYOUT_5POINT1));
        }
        if (channels == 8) {
            profile.channelMasks.push_back(AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                    AudioChannelLayout::LAYOUT_7POINT1));
        }
        caps.bitstream.push_back(std::move(profile));
    }
    // FL/FR + LFE + FC + RL/RR; a second rear pair permits 7.1 PCM.
    if ((speakers & 0x0f) != 0x0f) caps.channels = 2;
    else if (caps.channels != 8 || !(speakers & 0x40)) caps.channels = caps.channels >= 6 ? 6 : 2;
    std::sort(caps.carrierRates.begin(), caps.carrierRates.end());
    caps.carrierRates.erase(std::unique(caps.carrierRates.begin(), caps.carrierRates.end()),
                            caps.carrierRates.end());
    return caps;
}

bool setHdmiIec958(int card, int pcm, bool nonAudio) {
    const std::string path = "/dev/snd/controlC" + std::to_string(card);
    ::android::base::unique_fd fd(open(path.c_str(), O_RDWR | O_CLOEXEC));
    if (!fd.ok()) return false;
    struct snd_ctl_elem_info eld{};
    eld.id.iface = SNDRV_CTL_ELEM_IFACE_PCM;
    eld.id.device = pcm;
    memcpy(eld.id.name, "ELD", sizeof("ELD"));
    if (ioctl(fd.get(), SNDRV_CTL_IOCTL_ELEM_INFO, &eld)) return false;

    // generic_hdmi_build_controls() registers each PCM's IEC958 control
    // group just before the same PCM's ELD control. Match that group by numid,
    // not by a guessed ALSA card, PCM number, or IEC958 control index.
    struct snd_ctl_elem_list list{};
    if (ioctl(fd.get(), SNDRV_CTL_IOCTL_ELEM_LIST, &list) || !list.count || list.count > 4096) {
        return false;
    }
    std::vector<struct snd_ctl_elem_id> ids(list.count);
    list.space = ids.size();
    list.pids = ids.data();
    if (ioctl(fd.get(), SNDRV_CTL_IOCTL_ELEM_LIST, &list) || list.used > ids.size()) return false;
    struct snd_ctl_elem_value value{};
    for (size_t i = 0; i < list.used; ++i) {
        const auto& id = ids[i];
        if (id.iface == SNDRV_CTL_ELEM_IFACE_MIXER && id.numid < eld.id.numid &&
            eld.id.numid - id.numid <= 3 && id.numid > value.id.numid &&
            memcmp(id.name, "IEC958 Playback Default", sizeof("IEC958 Playback Default")) == 0) {
            value.id = id;
        }
    }
    if (!value.id.numid || ioctl(fd.get(), SNDRV_CTL_IOCTL_ELEM_READ, &value)) return false;
    constexpr uint8_t kNonAudio = 0x02;  // IEC958 AES0 non-audio bit
    if (nonAudio) value.value.iec958.status[0] |= kNonAudio;
    else value.value.iec958.status[0] &= ~kNonAudio;
    return ioctl(fd.get(), SNDRV_CTL_IOCTL_ELEM_WRITE, &value) >= 0;
}

}  // namespace

bool StreamPrimary::getHdmiProfiles(std::vector<AudioProfile>* profiles,
                                    std::vector<AudioFormatDescription>* encoded) {
    auto pcm = findConnectedHdmiPcm();
    if (!pcm) return false;
    AudioProfile profile;
    profile.format.type = AudioFormatType::PCM;
    profile.format.pcm = PcmType::INT_16_BIT;
    profile.sampleRates = {48000};
    auto caps = getHdmiCaps(pcm->first, pcm->second);
    const int channels = caps.channels;
    const auto append = [&](int mask) {
        profile.channelMasks.emplace_back(AudioChannelLayout::make<AudioChannelLayout::layoutMask>(mask));
    };
    append(AudioChannelLayout::LAYOUT_STEREO);
    if (channels >= 6) append(AudioChannelLayout::LAYOUT_5POINT1);
    if (channels == 8) append(AudioChannelLayout::LAYOUT_7POINT1);
    *profiles = {std::move(profile)};
    encoded->clear();
    for (auto& format : caps.bitstream) {
        encoded->push_back(format.format);
        profiles->push_back(std::move(format));
    }
    if (!caps.carrierRates.empty()) {
        AudioProfile iec;
        iec.format = {.type = AudioFormatType::NON_PCM, .pcm = PcmType::INT_16_BIT,
                      .encoding = "audio/x-iec61937"};
        iec.sampleRates = std::move(caps.carrierRates);
        iec.channelMasks.push_back(AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                AudioChannelLayout::LAYOUT_STEREO));
        encoded->push_back(iec.format);
        profiles->push_back(std::move(iec));
    }
    return true;
}

StreamPrimary::StreamPrimary(StreamContext* context, const Metadata& metadata)
    : StreamAlsaMonoPipe(context, metadata, 3 /*readWriteRetries*/),
      mIsAsynchronous(!!getContext().getAsyncCallback()),
      mStubDriver(getContext()) {
    context->startStreamDataProcessor();
}

::android::status_t StreamPrimary::init(DriverCallbackInterface* callback) {
    RETURN_STATUS_IF_ERROR(mStubDriver.init(callback));
    return StreamAlsaMonoPipe::init(callback);
}

::android::status_t StreamPrimary::drain(StreamDescriptor::DrainMode mode) {
    return isStubStreamOnWorker() ? mStubDriver.drain(mode) : StreamAlsaMonoPipe::drain(mode);
}

::android::status_t StreamPrimary::flush() {
    RETURN_STATUS_IF_ERROR(isStubStreamOnWorker() ? mStubDriver.flush()
                                                  : StreamAlsaMonoPipe::flush());
    // TODO(b/372951987): consider if this needs to be done from 'StreamInWorkerLogic::cycle'.
    return mIsInput ? standby() : ::android::OK;
}

::android::status_t StreamPrimary::pause() {
    return isStubStreamOnWorker() ? mStubDriver.pause() : StreamAlsaMonoPipe::pause();
}

void StreamPrimary::resetHdmiIec958() {
    if (mHdmiIec958Enabled) {
        setHdmiIec958(mCurrAlsaDeviceId.first, mCurrAlsaDeviceId.second, false);
        mHdmiIec958Enabled = false;
    }
}

::android::status_t StreamPrimary::standby() {
    if (isStubStreamOnWorker()) return mStubDriver.standby();
    const auto result = StreamAlsaMonoPipe::standby();
    resetHdmiIec958();
    return result;
}

::android::status_t StreamPrimary::start() {
    bool isStub = true, shutdownAlsaStream = false;
    {
        std::lock_guard l(mLock);
        isStub = mAlsaDeviceId == kStubDeviceId;
        shutdownAlsaStream =
                mCurrAlsaDeviceId != mAlsaDeviceId && mCurrAlsaDeviceId != kStubDeviceId;
        if (shutdownAlsaStream) resetHdmiIec958();
        mCurrAlsaDeviceId = mAlsaDeviceId;
        mCurrHdmi = mHdmi;
    }
    if (shutdownAlsaStream) {
        StreamAlsaMonoPipe::shutdown();  // Close currently opened ALSA devices.
    }
    if (isStub) {
        return mStubDriver.start();
    }
    RETURN_STATUS_IF_ERROR(StreamAlsaMonoPipe::start());
    if (getContext().getFormat().encoding == "audio/x-iec61937") {
        if (!mCurrHdmi || !setHdmiIec958(mCurrAlsaDeviceId.first, mCurrAlsaDeviceId.second, true)) {
            StreamAlsaMonoPipe::standby();
            return ::android::INVALID_OPERATION;
        }
        mHdmiIec958Enabled = true;
    }
    mStartTimeNs = ::android::uptimeNanos();
    mFramesSinceStart = 0;
    mSkipNextTransfer = false;
    return ::android::OK;
}

::android::status_t StreamPrimary::transfer(void* buffer, size_t frameCount,
                                            size_t* actualFrameCount, int32_t* latencyMs) {
    bool deviceChanged;
    {
        std::lock_guard l(mLock);
        deviceChanged = mAlsaDeviceId != mCurrAlsaDeviceId || mHdmi != mCurrHdmi;
    }
    if (deviceChanged) {
        // Rerouted while running, e.g. to a hotplugged HDMI sink.
        RETURN_STATUS_IF_ERROR(standby());
        RETURN_STATUS_IF_ERROR(start());
    }
    if (isStubStreamOnWorker()) {
        return mStubDriver.transfer(buffer, frameCount, actualFrameCount, latencyMs);
    }
    if (mCurrHdmi) {
        const auto layout = mContext.getChannelLayout();
        if (layout.getTag() == AudioChannelLayout::layoutMask) {
            const int mask = layout.get<AudioChannelLayout::layoutMask>();
            const int channels = mask == AudioChannelLayout::LAYOUT_7POINT1 ? 8
                    : mask == AudioChannelLayout::LAYOUT_5POINT1 ? 6 : 0;
            if (channels && mFrameSizeBytes == channels * sizeof(int16_t)) {
                auto* sample = static_cast<int16_t*>(buffer);
                // Android: FL FR FC LFE BL BR [SL SR]. HDA: FL FR BL BR FC LFE [SL SR].
                for (size_t i = 0; i < frameCount; ++i, sample += channels) {
                    std::rotate(sample + 2, sample + 4, sample + 6);
                }
            }
        }
        return StreamAlsaMonoPipe::transfer(buffer, frameCount, actualFrameCount, latencyMs);
    }
    // This is a workaround for the emulator implementation which has a host-side buffer
    // and is not being able to achieve real-time behavior similar to ADSPs (b/302587331).
    if (!mSkipNextTransfer) {
        RETURN_STATUS_IF_ERROR(
                StreamAlsaMonoPipe::transfer(buffer, frameCount, actualFrameCount, latencyMs));
    } else {
        LOG(DEBUG) << __func__ << ": skipping transfer (" << frameCount << " frames)";
        *actualFrameCount = frameCount;
        if (mIsInput) memset(buffer, 0, frameCount * mFrameSizeBytes);
        mSkipNextTransfer = false;
    }
    if (!mIsAsynchronous) {
        const long bufferDurationUs =
                (*actualFrameCount) * MICROS_PER_SECOND / mContext.getSampleRate();
        const auto totalDurationUs =
                (::android::uptimeNanos() - mStartTimeNs) / NANOS_PER_MICROSECOND;
        mFramesSinceStart += *actualFrameCount;
        const long totalOffsetUs =
                mFramesSinceStart * MICROS_PER_SECOND / mContext.getSampleRate() - totalDurationUs;
        LOG(VERBOSE) << __func__ << ": totalOffsetUs " << totalOffsetUs;
        if (totalOffsetUs > 0) {
            const long sleepTimeUs = std::min(totalOffsetUs, bufferDurationUs);
            LOG(VERBOSE) << __func__ << ": sleeping for " << sleepTimeUs << " us";
            usleep(sleepTimeUs);
        } else {
            mSkipNextTransfer = true;
        }
    } else {
        LOG(VERBOSE) << __func__ << ": asynchronous transfer";
    }
    return ::android::OK;
}

::android::status_t StreamPrimary::refinePosition(StreamDescriptor::Position*) {
    // Since not all data is actually sent to the HAL, use the position maintained by Stream class
    // which accounts for all frames passed from / to the client.
    return ::android::OK;
}

void StreamPrimary::shutdown() {
    StreamAlsaMonoPipe::shutdown();
    resetHdmiIec958();
    mStubDriver.shutdown();
}

ndk::ScopedAStatus StreamPrimary::setConnectedDevices(const ConnectedDevices& devices) {
    LOG(DEBUG) << __func__ << ": " << ::android::internal::ToString(devices);
    if (devices.size() > 1) {
        LOG(ERROR) << __func__ << ": primary stream can only be connected to one device, got: "
                   << devices.size();
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    {
        const bool useStubDriver = devices.empty() || useStubStream(mIsInput, devices[0]);
        std::lock_guard l(mLock);
        mAlsaDeviceId = useStubDriver ? kStubDeviceId : getCardAndDeviceId(devices);
        mHdmi = !useStubDriver && !mIsInput &&
                devices[0].type.connection == AudioDeviceDescription::CONNECTION_HDMI;
    }
    if (!devices.empty()) {
        auto streamDataProcessor = getContext().getStreamDataProcessor().lock();
        if (streamDataProcessor != nullptr) {
            streamDataProcessor->setAudioDevice(devices[0]);
        }
    }
    return StreamAlsaMonoPipe::setConnectedDevices(devices);
}

std::vector<alsa::DeviceProfile> StreamPrimary::getDeviceProfiles() {
    return {alsa::DeviceProfile{.card = mCurrAlsaDeviceId.first,
                                .device = mCurrAlsaDeviceId.second,
                                .direction = mIsInput ? PCM_IN : PCM_OUT,
                                .isExternal = false}};
}

bool StreamPrimary::isStubStream() {
    std::lock_guard l(mLock);
    return mAlsaDeviceId == kStubDeviceId;
}

// static
StreamPrimary::AlsaDeviceId StreamPrimary::getCardAndDeviceId(
        const std::vector<AudioDevice>& devices) {
    if (devices.empty()) {
        return kDefaultCardAndDeviceId;
    }
    // Hotplugged HDMI sinks are connected without an ALSA address.
    if (devices[0].type.connection == AudioDeviceDescription::CONNECTION_HDMI &&
        (devices[0].address.getTag() != AudioDeviceAddress::id ||
         devices[0].address.get<AudioDeviceAddress::id>().find("CARD_") == std::string::npos)) {
        if (auto pcm = findConnectedHdmiPcm(); pcm.has_value()) return *pcm;
    }
    if (devices[0].address.getTag() != AudioDeviceAddress::id) {
        return kDefaultCardAndDeviceId;
    }
    std::string deviceAddress = devices[0].address.get<AudioDeviceAddress::id>();
    AlsaDeviceId cardAndDeviceId;
    if (const size_t suffixPos = deviceAddress.rfind("CARD_");
        suffixPos == std::string::npos ||
        sscanf(deviceAddress.c_str() + suffixPos, "CARD_%d_DEV_%d", &cardAndDeviceId.first,
               &cardAndDeviceId.second) != 2) {
        return kDefaultCardAndDeviceId;
    }
    LOG(DEBUG) << __func__ << ": parsed with card id " << cardAndDeviceId.first << ", device id "
               << cardAndDeviceId.second;
    return cardAndDeviceId;
}

// static
bool StreamPrimary::useStubStream(
        bool isInput, const ::aidl::android::media::audio::common::AudioDevice& device) {
    static const bool kSimulateInput =
            GetBoolProperty("ro.boot.audio.tinyalsa.simulate_input", false);
    static const bool kSimulateOutput =
            GetBoolProperty("ro.boot.audio.tinyalsa.ignore_output", false);
    if (isInput) {
        return kSimulateInput || device.type.type == AudioDeviceType::IN_TELEPHONY_RX ||
               device.type.type == AudioDeviceType::IN_FM_TUNER ||
               device.type.connection == AudioDeviceDescription::CONNECTION_BUS /*deprecated */;
    }
    return kSimulateOutput || device.type.type == AudioDeviceType::OUT_TELEPHONY_TX ||
           // AUDIO_DEVICE_OUT_BUS: a device with no connection type.
           (device.type.type == AudioDeviceType::OUT_DEVICE && device.type.connection.empty()) ||
           device.type.connection == AudioDeviceDescription::CONNECTION_BUS /*deprecated*/;
}

StreamInPrimary::StreamInPrimary(StreamContext&& context, const SinkMetadata& sinkMetadata,
                                 const std::vector<MicrophoneInfo>& microphones)
    : StreamIn(std::move(context), microphones),
      StreamPrimary(&mContextInstance, sinkMetadata),
      StreamInHwGainHelper(&mContextInstance) {}

ndk::ScopedAStatus StreamInPrimary::getHwGain(std::vector<float>* _aidl_return) {
    if (isStubStream()) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    if (mHwGains.empty()) {
        float gain;
        RETURN_STATUS_IF_ERROR(primary::PrimaryMixer::getInstance().getMicGain(&gain));
        _aidl_return->resize(mChannelCount, gain);
        RETURN_STATUS_IF_ERROR(setHwGainImpl(*_aidl_return));
    }
    return getHwGainImpl(_aidl_return);
}

ndk::ScopedAStatus StreamInPrimary::setHwGain(const std::vector<float>& in_channelGains) {
    if (isStubStream()) {
        LOG(DEBUG) << __func__ << ": gains " << ::android::internal::ToString(in_channelGains);
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    auto currentGains = mHwGains;
    RETURN_STATUS_IF_ERROR(setHwGainImpl(in_channelGains));
    if (in_channelGains.size() < 1) {
        LOG(FATAL) << __func__ << ": unexpected gain vector size: " << in_channelGains.size();
    }
    if (auto status = primary::PrimaryMixer::getInstance().setMicGain(in_channelGains[0]);
        !status.isOk()) {
        mHwGains = currentGains;
        return status;
    }
    float gain;
    RETURN_STATUS_IF_ERROR(primary::PrimaryMixer::getInstance().getMicGain(&gain));
    // Due to rounding errors, round trip conversions between percents and indexed values may not
    // match.
    if (gain != in_channelGains[0]) {
        LOG(WARNING) << __func__ << ": unmatched gain: set: " << in_channelGains[0]
                     << ", from mixer: " << gain;
    }
    return ndk::ScopedAStatus::ok();
}

StreamOutPrimary::StreamOutPrimary(StreamContext&& context, const SourceMetadata& sourceMetadata,
                                   const std::optional<AudioOffloadInfo>& offloadInfo)
    : StreamOut(std::move(context), offloadInfo),
      StreamPrimary(&mContextInstance, sourceMetadata),
      StreamOutHwVolumeHelper(&mContextInstance) {}

ndk::ScopedAStatus StreamOutPrimary::getHwVolume(std::vector<float>* _aidl_return) {
    if (isStubStream()) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    if (mHwVolumes.empty()) {
        RETURN_STATUS_IF_ERROR(primary::PrimaryMixer::getInstance().getVolumes(_aidl_return));
        _aidl_return->resize(mChannelCount);
        RETURN_STATUS_IF_ERROR(setHwVolumeImpl(*_aidl_return));
    }
    return getHwVolumeImpl(_aidl_return);
}

ndk::ScopedAStatus StreamOutPrimary::setHwVolume(const std::vector<float>& in_channelVolumes) {
    if (isStubStream()) {
        LOG(DEBUG) << __func__ << ": volumes " << ::android::internal::ToString(in_channelVolumes);
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    auto currentVolumes = mHwVolumes;
    RETURN_STATUS_IF_ERROR(setHwVolumeImpl(in_channelVolumes));
    if (auto status = primary::PrimaryMixer::getInstance().setVolumes(in_channelVolumes);
        !status.isOk()) {
        mHwVolumes = currentVolumes;
        return status;
    }
    std::vector<float> volumes;
    RETURN_STATUS_IF_ERROR(primary::PrimaryMixer::getInstance().getVolumes(&volumes));
    // Due to rounding errors, round trip conversions between percents and indexed values may not
    // match.
    if (volumes != in_channelVolumes) {
        LOG(WARNING) << __func__ << ": unmatched volumes: set: "
                     << ::android::internal::ToString(in_channelVolumes)
                     << ", from mixer: " << ::android::internal::ToString(volumes);
    }
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::audio::core
