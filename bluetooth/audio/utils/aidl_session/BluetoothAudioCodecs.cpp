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

#define LOG_TAG "BTAudioCodecsAidl"

#include "BluetoothAudioCodecs.h"

#include <aidl/android/hardware/bluetooth/audio/AacCapabilities.h>
#include <aidl/android/hardware/bluetooth/audio/AacObjectType.h>
#include <aidl/android/hardware/bluetooth/audio/AptxCapabilities.h>
#include <aidl/android/hardware/bluetooth/audio/ChannelMode.h>
#include <aidl/android/hardware/bluetooth/audio/LdacCapabilities.h>
#include <aidl/android/hardware/bluetooth/audio/LdacChannelMode.h>
#include <aidl/android/hardware/bluetooth/audio/LdacQualityIndex.h>
#include <aidl/android/hardware/bluetooth/audio/LeAudioConfiguration.h>
#include <aidl/android/hardware/bluetooth/audio/OpusCapabilities.h>
#include <aidl/android/hardware/bluetooth/audio/OpusConfiguration.h>
#include <aidl/android/hardware/bluetooth/audio/SbcCapabilities.h>
#include <aidl/android/hardware/bluetooth/audio/SbcChannelMode.h>
#include <android-base/logging.h>

#include <bitset>
#include <map>
#include "BluetoothHfpCodecsProvider.h"
#include "BluetoothLeAudioAseConfigurationSettingProvider.h"
#include "BluetoothLeAudioCodecsProvider.h"

namespace aidl {
namespace android {
namespace hardware {
namespace bluetooth {
namespace audio {

static const PcmCapabilities kDefaultSoftwarePcmCapabilities = {
        .sampleRateHz = {8000, 16000, 24000, 32000, 44100, 48000, 88200, 96000},
        .channelMode = {ChannelMode::MONO, ChannelMode::STEREO},
        .bitsPerSample = {16, 24, 32},
        .dataIntervalUs = {},
};

static const SbcCapabilities kDefaultOffloadSbcCapability = {
        .sampleRateHz = {44100},
        .channelMode = {SbcChannelMode::MONO, SbcChannelMode::JOINT_STEREO},
        .blockLength = {4, 8, 12, 16},
        .numSubbands = {8},
        .allocMethod = {SbcAllocMethod::ALLOC_MD_L},
        .bitsPerSample = {16},
        .minBitpool = 2,
        .maxBitpool = 53};

static const AacCapabilities kDefaultOffloadAacCapability = {
        .objectType = {AacObjectType::MPEG2_LC},
        .sampleRateHz = {44100, 48000},
        .channelMode = {ChannelMode::STEREO},
        .variableBitRateSupported = true,
        .bitsPerSample = {16}};

static const LdacCapabilities kDefaultOffloadLdacCapability = {
        .sampleRateHz = {44100, 48000, 88200, 96000},
        .channelMode = {LdacChannelMode::DUAL, LdacChannelMode::STEREO},
        .qualityIndex = {LdacQualityIndex::HIGH, LdacQualityIndex::MID, LdacQualityIndex::LOW,
                         LdacQualityIndex::ABR},
        .bitsPerSample = {16, 24, 32}};

static const AptxCapabilities kDefaultOffloadAptxCapability = {
        .sampleRateHz = {44100, 48000},
        .channelMode = {ChannelMode::STEREO},
        .bitsPerSample = {16},
};

static const AptxCapabilities kDefaultOffloadAptxHdCapability = {
        .sampleRateHz = {44100, 48000},
        .channelMode = {ChannelMode::STEREO},
        .bitsPerSample = {16, 24},
};

static const OpusCapabilities kDefaultOffloadOpusCapability = {
        .samplingFrequencyHz = {48000},
        .frameDurationUs = {10000, 20000},
        .channelMode = {ChannelMode::MONO, ChannelMode::STEREO},
};

const std::vector<CodecCapabilities> kDefaultOffloadA2dpCodecCapabilities = {
        {.codecType = CodecType::SBC, .capabilities = {}},
        {.codecType = CodecType::AAC, .capabilities = {}},
        {.codecType = CodecType::LDAC, .capabilities = {}},
        {.codecType = CodecType::APTX, .capabilities = {}},
        {.codecType = CodecType::APTX_HD, .capabilities = {}},
        {.codecType = CodecType::OPUS, .capabilities = {}}};

std::vector<LeAudioCodecCapabilitiesSetting> kDefaultOffloadLeAudioCapabilities;
std::vector<CodecInfo> kDefaultOffloadHfpCodecInfo;

template <class T>
bool BluetoothAudioCodecs::ContainedInVector(const std::vector<T>& vector,
                                             const typename identity<T>::type& target) {
    return std::find(vector.begin(), vector.end(), target) != vector.end();
}

bool BluetoothAudioCodecs::IsOffloadSbcConfigurationValid(
        const CodecConfiguration::CodecSpecific& codec_specific) {
    if (codec_specific.getTag() != CodecConfiguration::CodecSpecific::sbcConfig) {
        LOG(WARNING) << __func__ << ": Invalid CodecSpecific=" << codec_specific.toString();
        return false;
    }
    const SbcConfiguration sbc_data =
            codec_specific.get<CodecConfiguration::CodecSpecific::sbcConfig>();

    if (ContainedInVector(kDefaultOffloadSbcCapability.sampleRateHz, sbc_data.sampleRateHz) &&
        ContainedInVector(kDefaultOffloadSbcCapability.blockLength, sbc_data.blockLength) &&
        ContainedInVector(kDefaultOffloadSbcCapability.numSubbands, sbc_data.numSubbands) &&
        ContainedInVector(kDefaultOffloadSbcCapability.bitsPerSample, sbc_data.bitsPerSample) &&
        ContainedInVector(kDefaultOffloadSbcCapability.channelMode, sbc_data.channelMode) &&
        ContainedInVector(kDefaultOffloadSbcCapability.allocMethod, sbc_data.allocMethod) &&
        sbc_data.minBitpool <= sbc_data.maxBitpool &&
        kDefaultOffloadSbcCapability.minBitpool <= sbc_data.minBitpool &&
        kDefaultOffloadSbcCapability.maxBitpool >= sbc_data.maxBitpool) {
        return true;
    }
    LOG(WARNING) << __func__ << ": Unsupported CodecSpecific=" << codec_specific.toString();
    return false;
}

bool BluetoothAudioCodecs::IsOffloadAacConfigurationValid(
        const CodecConfiguration::CodecSpecific& codec_specific) {
    if (codec_specific.getTag() != CodecConfiguration::CodecSpecific::aacConfig) {
        LOG(WARNING) << __func__ << ": Invalid CodecSpecific=" << codec_specific.toString();
        return false;
    }
    const AacConfiguration aac_data =
            codec_specific.get<CodecConfiguration::CodecSpecific::aacConfig>();

    if (ContainedInVector(kDefaultOffloadAacCapability.sampleRateHz, aac_data.sampleRateHz) &&
        ContainedInVector(kDefaultOffloadAacCapability.bitsPerSample, aac_data.bitsPerSample) &&
        ContainedInVector(kDefaultOffloadAacCapability.channelMode, aac_data.channelMode) &&
        ContainedInVector(kDefaultOffloadAacCapability.objectType, aac_data.objectType) &&
        (!aac_data.variableBitRateEnabled ||
         kDefaultOffloadAacCapability.variableBitRateSupported)) {
        return true;
    }
    LOG(WARNING) << __func__ << ": Unsupported CodecSpecific=" << codec_specific.toString();
    return false;
}

bool BluetoothAudioCodecs::IsOffloadLdacConfigurationValid(
        const CodecConfiguration::CodecSpecific& codec_specific) {
    if (codec_specific.getTag() != CodecConfiguration::CodecSpecific::ldacConfig) {
        LOG(WARNING) << __func__ << ": Invalid CodecSpecific=" << codec_specific.toString();
        return false;
    }
    const LdacConfiguration ldac_data =
            codec_specific.get<CodecConfiguration::CodecSpecific::ldacConfig>();

    if (ContainedInVector(kDefaultOffloadLdacCapability.sampleRateHz, ldac_data.sampleRateHz) &&
        ContainedInVector(kDefaultOffloadLdacCapability.bitsPerSample, ldac_data.bitsPerSample) &&
        ContainedInVector(kDefaultOffloadLdacCapability.channelMode, ldac_data.channelMode) &&
        ContainedInVector(kDefaultOffloadLdacCapability.qualityIndex, ldac_data.qualityIndex)) {
        return true;
    }
    LOG(WARNING) << __func__ << ": Unsupported CodecSpecific=" << codec_specific.toString();
    return false;
}

bool BluetoothAudioCodecs::IsOffloadAptxConfigurationValid(
        const CodecConfiguration::CodecSpecific& codec_specific) {
    if (codec_specific.getTag() != CodecConfiguration::CodecSpecific::aptxConfig) {
        LOG(WARNING) << __func__ << ": Invalid CodecSpecific=" << codec_specific.toString();
        return false;
    }
    const AptxConfiguration aptx_data =
            codec_specific.get<CodecConfiguration::CodecSpecific::aptxConfig>();

    if (ContainedInVector(kDefaultOffloadAptxCapability.sampleRateHz, aptx_data.sampleRateHz) &&
        ContainedInVector(kDefaultOffloadAptxCapability.bitsPerSample, aptx_data.bitsPerSample) &&
        ContainedInVector(kDefaultOffloadAptxCapability.channelMode, aptx_data.channelMode)) {
        return true;
    }
    LOG(WARNING) << __func__ << ": Unsupported CodecSpecific=" << codec_specific.toString();
    return false;
}

bool BluetoothAudioCodecs::IsOffloadAptxHdConfigurationValid(
        const CodecConfiguration::CodecSpecific& codec_specific) {
    if (codec_specific.getTag() != CodecConfiguration::CodecSpecific::aptxConfig) {
        LOG(WARNING) << __func__ << ": Invalid CodecSpecific=" << codec_specific.toString();
        return false;
    }
    const AptxConfiguration aptx_data =
            codec_specific.get<CodecConfiguration::CodecSpecific::aptxConfig>();

    if (ContainedInVector(kDefaultOffloadAptxHdCapability.sampleRateHz, aptx_data.sampleRateHz) &&
        ContainedInVector(kDefaultOffloadAptxHdCapability.bitsPerSample, aptx_data.bitsPerSample) &&
        ContainedInVector(kDefaultOffloadAptxHdCapability.channelMode, aptx_data.channelMode)) {
        return true;
    }
    LOG(WARNING) << __func__ << ": Unsupported CodecSpecific=" << codec_specific.toString();
    return false;
}

bool BluetoothAudioCodecs::IsOffloadOpusConfigurationValid(
        const CodecConfiguration::CodecSpecific& codec_specific) {
    if (codec_specific.getTag() != CodecConfiguration::CodecSpecific::opusConfig) {
        LOG(WARNING) << __func__ << ": Invalid CodecSpecific=" << codec_specific.toString();
        return false;
    }
    std::optional<OpusConfiguration> opus_data =
            codec_specific.get<CodecConfiguration::CodecSpecific::opusConfig>();

    if (opus_data.has_value() &&
        ContainedInVector(kDefaultOffloadOpusCapability.samplingFrequencyHz,
                          opus_data->samplingFrequencyHz) &&
        ContainedInVector(kDefaultOffloadOpusCapability.frameDurationUs,
                          opus_data->frameDurationUs) &&
        ContainedInVector(kDefaultOffloadOpusCapability.channelMode, opus_data->channelMode)) {
        return true;
    }
    LOG(WARNING) << __func__ << ": Unsupported CodecSpecific=" << codec_specific.toString();
    return false;
}

std::vector<PcmCapabilities> BluetoothAudioCodecs::GetSoftwarePcmCapabilities() {
    return {kDefaultSoftwarePcmCapabilities};
}

std::vector<CodecCapabilities> BluetoothAudioCodecs::GetA2dpOffloadCodecCapabilities(
        const SessionType& session_type) {
    if (session_type != SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH &&
        session_type != SessionType::A2DP_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
        return {};
    }
    std::vector<CodecCapabilities> offload_a2dp_codec_capabilities =
            kDefaultOffloadA2dpCodecCapabilities;
    for (auto& codec_capability : offload_a2dp_codec_capabilities) {
        switch (codec_capability.codecType) {
            case CodecType::SBC:
                codec_capability.capabilities.set<CodecCapabilities::Capabilities::sbcCapabilities>(
                        kDefaultOffloadSbcCapability);
                break;
            case CodecType::AAC:
                codec_capability.capabilities.set<CodecCapabilities::Capabilities::aacCapabilities>(
                        kDefaultOffloadAacCapability);
                break;
            case CodecType::LDAC:
                codec_capability.capabilities
                        .set<CodecCapabilities::Capabilities::ldacCapabilities>(
                                kDefaultOffloadLdacCapability);
                break;
            case CodecType::APTX:
                codec_capability.capabilities
                        .set<CodecCapabilities::Capabilities::aptxCapabilities>(
                                kDefaultOffloadAptxCapability);
                break;
            case CodecType::APTX_HD:
                codec_capability.capabilities
                        .set<CodecCapabilities::Capabilities::aptxCapabilities>(
                                kDefaultOffloadAptxHdCapability);
                break;
            case CodecType::OPUS:
                codec_capability.capabilities
                        .set<CodecCapabilities::Capabilities::opusCapabilities>(
                                kDefaultOffloadOpusCapability);
                break;
            case CodecType::UNKNOWN:
            case CodecType::VENDOR:
            case CodecType::LC3:
            case CodecType::APTX_ADAPTIVE:
            case CodecType::APTX_ADAPTIVE_LE:
            case CodecType::APTX_ADAPTIVE_LEX:
                break;
        }
    }
    return offload_a2dp_codec_capabilities;
}

bool BluetoothAudioCodecs::IsSoftwarePcmConfigurationValid(const PcmConfiguration& pcm_config) {
    if (ContainedInVector(kDefaultSoftwarePcmCapabilities.sampleRateHz, pcm_config.sampleRateHz) &&
        ContainedInVector(kDefaultSoftwarePcmCapabilities.bitsPerSample,
                          pcm_config.bitsPerSample) &&
        ContainedInVector(kDefaultSoftwarePcmCapabilities.channelMode, pcm_config.channelMode)
        // data interval is not checked for now
        // && pcm_config.dataIntervalUs != 0
    ) {
        return true;
    }
    LOG(WARNING) << __func__ << ": Unsupported CodecSpecific=" << pcm_config.toString();
    return false;
}

bool BluetoothAudioCodecs::IsOffloadCodecConfigurationValid(
        const SessionType& session_type, const CodecConfiguration& codec_config) {
    if (session_type != SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH &&
        session_type != SessionType::A2DP_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
        LOG(ERROR) << __func__ << ": Invalid SessionType=" << toString(session_type);
        return false;
    }
    const CodecConfiguration::CodecSpecific& codec_specific = codec_config.config;
    switch (codec_config.codecType) {
        case CodecType::SBC:
            if (IsOffloadSbcConfigurationValid(codec_specific)) {
                return true;
            }
            break;
        case CodecType::AAC:
            if (IsOffloadAacConfigurationValid(codec_specific)) {
                return true;
            }
            break;
        case CodecType::LDAC:
            if (IsOffloadLdacConfigurationValid(codec_specific)) {
                return true;
            }
            break;
        case CodecType::APTX:
            if (IsOffloadAptxConfigurationValid(codec_specific)) {
                return true;
            }
            break;
        case CodecType::APTX_HD:
            if (IsOffloadAptxHdConfigurationValid(codec_specific)) {
                return true;
            }
            break;
        case CodecType::OPUS:
            if (IsOffloadOpusConfigurationValid(codec_specific)) {
                return true;
            }
            break;
        case CodecType::APTX_ADAPTIVE:
        case CodecType::APTX_ADAPTIVE_LE:
        case CodecType::APTX_ADAPTIVE_LEX:
        case CodecType::LC3:
        case CodecType::UNKNOWN:
        case CodecType::VENDOR:
            break;
    }
    return false;
}

std::vector<LeAudioCodecCapabilitiesSetting>
BluetoothAudioCodecs::GetLeAudioOffloadCodecCapabilities(const SessionType& session_type) {
    if (session_type != SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH &&
        session_type != SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH &&
        session_type != SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
        return std::vector<LeAudioCodecCapabilitiesSetting>(0);
    }

    if (kDefaultOffloadLeAudioCapabilities.empty()) {
        kDefaultOffloadLeAudioCapabilities =
                BluetoothLeAudioCodecsProvider::GetLeAudioCodecCapabilities();
    }
    return kDefaultOffloadLeAudioCapabilities;
}

std::vector<CodecInfo> BluetoothAudioCodecs::GetCodecInfo(const SessionType& session_type) {
    switch (session_type) {
        case SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH:
        case SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH:
        case SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_ENCODING_DATAPATH:
            return GetLeAudioOffloadCodecInfo(session_type);
        case SessionType::HFP_HARDWARE_OFFLOAD_DATAPATH:
            return GetHfpOffloadCodecInfo();
        default:
            return std::vector<CodecInfo>();
    }
}

std::vector<CodecInfo> BluetoothAudioCodecs::GetLeAudioOffloadCodecInfo(
        const SessionType& session_type) {
    if (session_type != SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH &&
        session_type != SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH &&
        session_type != SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_ENCODING_DATAPATH &&
        session_type != SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
        return std::vector<CodecInfo>();
    }

    const auto& codec_info = BluetoothLeAudioCodecsProvider::GetLeAudioCodecInfo();

    auto it = codec_info.find(session_type);
    if (it == codec_info.end()) return std::vector<CodecInfo>();
    return it->second;
}

std::vector<CodecInfo> BluetoothAudioCodecs::GetHfpOffloadCodecInfo() {
    if (kDefaultOffloadHfpCodecInfo.empty()) {
        auto hfp_offload_setting = BluetoothHfpCodecsProvider::ParseFromHfpOffloadSettingFile();
        // Load file into list
        kDefaultOffloadHfpCodecInfo =
                BluetoothHfpCodecsProvider::GetHfpAudioCodecInfo(hfp_offload_setting);
    }
    return kDefaultOffloadHfpCodecInfo;
}

std::vector<std::pair<std::string, LeAudioAseConfigurationSetting>>
BluetoothAudioCodecs::GetLeAudioAseConfigurationSettings() {
    return AudioSetConfigurationProviderJson::GetLeAudioAseConfigurationSettings();
}

constexpr uint8_t kLtvTypeSamplingFrequencies = 0x01;
constexpr uint8_t kLtvTypeChannelCounts = 0x03;
constexpr uint8_t kLtvTypeOctetsPerFrame = 0x04;

const std::map<CodecSpecificConfigurationLtv::SamplingFrequency, uint32_t>
        BluetoothAudioCodecs::freq_to_support_bitmask_map = {
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ8000,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ8000},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ11025,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ11025},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ16000,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ16000},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ22050,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ22050},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ24000,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ24000},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ32000,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ32000},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ48000,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ48000},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ88200,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ88200},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ96000,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ96000},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ176400,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ176400},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ192000,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ192000},
                {CodecSpecificConfigurationLtv::SamplingFrequency::HZ384000,
                 CodecSpecificCapabilitiesLtv::SupportedSamplingFrequencies::HZ384000},
};

bool BluetoothAudioCodecs::ParseOpusCapabilities(
        const std::vector<uint8_t>& rawCapabilities,
        GoogleOpusCapabilities& outCapabilities) {
    size_t idx = 0;
    while (idx < rawCapabilities.size()) {
        if (idx + 2 > rawCapabilities.size()) {
            return false;
        }
        uint8_t length = rawCapabilities[idx++];
        if (length == 0) {
            return false;
        }
        if (idx + length > rawCapabilities.size()) {
            return false;
        }
        uint8_t type = rawCapabilities[idx++];
        uint8_t valueLength = length - 1;

        if (type == kLtvTypeSamplingFrequencies) {
            if (valueLength < 2) return false;
            outCapabilities.supportedSamplingFrequencies =
                    rawCapabilities[idx] | (rawCapabilities[idx + 1] << 8);
        } else if (type == kLtvTypeChannelCounts) {
            if (valueLength < 1) return false;
            outCapabilities.supportedChannelCounts = rawCapabilities[idx];
        } else if (type == kLtvTypeOctetsPerFrame) {
            if (valueLength < 4) return false;
            outCapabilities.minOctets =
                    rawCapabilities[idx] | (rawCapabilities[idx + 1] << 8);
            outCapabilities.maxOctets =
                    rawCapabilities[idx + 2] | (rawCapabilities[idx + 3] << 8);
        }
        idx += valueLength;
    }
    return true;
}

bool BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(
        const std::vector<CodecSpecificConfigurationLtv>& codec_cfg,
        const std::optional<std::vector<uint8_t>>& vendor_capabilities) {
    if (!vendor_capabilities.has_value()) {
        LOG(WARNING) << __func__ << ": No vendor capabilities provided.";
        return false;
    }

    GoogleOpusCapabilities opusCapabilities;
    if (!ParseOpusCapabilities(vendor_capabilities.value(), opusCapabilities)) {
        LOG(ERROR) << __func__ << ": Failed to parse Opus capabilities.";
        return false;
    }

    std::map<CodecSpecificConfigurationLtv::Tag, CodecSpecificConfigurationLtv> cfg_tag_map;
    for (const auto& codec_cfg_data : codec_cfg) {
        cfg_tag_map[codec_cfg_data.getTag()] = codec_cfg_data;
    }

    auto freq_it = cfg_tag_map.find(CodecSpecificConfigurationLtv::Tag::samplingFrequency);
    if (freq_it != cfg_tag_map.end()) {
        auto req_freq = freq_it->second
                .get<CodecSpecificConfigurationLtv::Tag::samplingFrequency>();
        auto p = freq_to_support_bitmask_map.find(req_freq);
        if (p != freq_to_support_bitmask_map.end()) {
            if (!(opusCapabilities.supportedSamplingFrequencies & p->second)) {
                LOG(WARNING) << __func__ << ": Requested frequency "
                             << static_cast<int>(req_freq)
                             << " not supported by device (bitmask: "
                             << opusCapabilities.supportedSamplingFrequencies << ")";
                return false;
            }
        } else {
            LOG(WARNING) << __func__ << ": Requested frequency " << static_cast<int>(req_freq)
                         << " is not supported or mapped in freq_to_support_bitmask_map.";
            return false;
        }
    }

    auto chan_it = cfg_tag_map.find(CodecSpecificConfigurationLtv::Tag::audioChannelAllocation);
    if (chan_it != cfg_tag_map.end()) {
        auto req_channel = chan_it->second
                .get<CodecSpecificConfigurationLtv::Tag::audioChannelAllocation>();
        int req_count = std::bitset<32>(req_channel.bitmask).count();
        if (req_count > 0 && req_count <= 8) {
            if (!(opusCapabilities.supportedChannelCounts & (1 << (req_count - 1)))) {
                LOG(WARNING) << __func__ << ": Requested channel count " << req_count
                             << " not supported by device (supportedChannelCounts: "
                             << static_cast<int>(opusCapabilities.supportedChannelCounts) << ")";
                return false;
            }
        } else {
            LOG(WARNING) << __func__ << ": Invalid or unsupported requested channel count " << req_count;
            return false;
        }
    }

    auto octets_it = cfg_tag_map.find(CodecSpecificConfigurationLtv::Tag::octetsPerCodecFrame);
    if (octets_it != cfg_tag_map.end()) {
        auto req_octets = octets_it->second
                .get<CodecSpecificConfigurationLtv::Tag::octetsPerCodecFrame>().value;
        if (opusCapabilities.maxOctets > 0 &&
            (req_octets < opusCapabilities.minOctets || req_octets > opusCapabilities.maxOctets)) {
            LOG(WARNING) << __func__ << ": Requested octets " << req_octets
                         << " out of supported range [" << opusCapabilities.minOctets
                         << ", " << opusCapabilities.maxOctets << "]";
            return false;
        }
    }

    return true;
}

}  // namespace audio
}  // namespace bluetooth
}  // namespace hardware
}  // namespace android
}  // namespace aidl
