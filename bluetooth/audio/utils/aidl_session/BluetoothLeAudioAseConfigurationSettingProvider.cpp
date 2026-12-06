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

#include "BluetoothLeAudioAseConfigurationSettingProvider.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

#define LOG_TAG "BTAudioAseConfigAidl"

#include <aidl/android/hardware/bluetooth/audio/AudioConfiguration.h>
#include <aidl/android/hardware/bluetooth/audio/AudioContext.h>
#include <aidl/android/hardware/bluetooth/audio/BluetoothAudioStatus.h>
#include <aidl/android/hardware/bluetooth/audio/CodecId.h>
#include <aidl/android/hardware/bluetooth/audio/CodecSpecificCapabilitiesLtv.h>
#include <aidl/android/hardware/bluetooth/audio/CodecSpecificConfigurationLtv.h>
#include <aidl/android/hardware/bluetooth/audio/ConfigurationFlags.h>
#include <aidl/android/hardware/bluetooth/audio/LeAudioAseConfiguration.h>
#include <aidl/android/hardware/bluetooth/audio/Phy.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <com_android_btaudio_hal_flags.h>

#include "BluetoothAudioType.h"
#include "flatbuffers/idl.h"
#include "flatbuffers/util.h"

#define STREAM_TO_UINT8(u8, p)  \
    {                           \
        (u8) = (uint8_t)(*(p)); \
        (p) += 1;               \
    }
#define STREAM_TO_UINT16(u16, p)                                      \
    {                                                                 \
        (u16) = ((uint16_t)(*(p)) + (((uint16_t)(*((p) + 1))) << 8)); \
        (p) += 2;                                                     \
    }
#define STREAM_TO_UINT32(u32, p)                                                           \
    {                                                                                      \
        (u32) = (((uint32_t)(*(p))) + ((((uint32_t)(*((p) + 1)))) << 8) +                  \
                 ((((uint32_t)(*((p) + 2)))) << 16) + ((((uint32_t)(*((p) + 3)))) << 24)); \
        (p) += 4;                                                                          \
    }

constexpr char kPropertyLc3SwOffload[] = "persist.bluetooth.leaudio_sw_offload.lc3.enabled";

namespace aidl {
namespace android {
namespace hardware {
namespace bluetooth {
namespace audio {

namespace {

const std::vector<ConfigurationSetFile> kLeAudioSetConfigs = {
        {.schema = "/vendor/etc/aidl/le_audio/aidl_audio_set_configurations.bfbs",
         .content = "/vendor/etc/aidl/le_audio/aidl_audio_set_configurations.json"},
        {.schema = "/vendor/etc/aidl/le_audio/aidl_audio_set_configurations.bfbs",
         .content = "/vendor/etc/aidl/le_audio/aidl_default_audio_set_configurations.json"},
};
const std::vector<ConfigurationSetFile> kLeAudioSetScenarios = {
        {.schema = "/vendor/etc/aidl/le_audio/aidl_audio_set_scenarios.bfbs",
         .content = "/vendor/etc/aidl/le_audio/aidl_audio_set_scenarios.json"},
        {.schema = "/vendor/etc/aidl/le_audio/aidl_audio_set_scenarios.bfbs",
         .content = "/vendor/etc/aidl/le_audio/aidl_default_audio_set_scenarios.json"},
};

constexpr uint8_t kVendorCodecConfigReservation = 32;
constexpr std::string_view kDefaultQos = "QoS_Config_Balanced_Reliability";

const flatbuffers::Vector<uint8_t>* GetCodecSpecificParamValue(
        const flatbuffers::Vector<flatbuffers::Offset<le_audio::CodecSpecificConfiguration>>*
                flat_codec_specific_params,
        le_audio::CodecSpecificLtvGenericTypes type) {
    if (flat_codec_specific_params == nullptr) {
        return nullptr;
    }
    auto it = std::find_if(flat_codec_specific_params->cbegin(), flat_codec_specific_params->cend(),
                           [&type](const auto& csc) { return (csc->type() == type); });
    if (it == flat_codec_specific_params->cend()) {
        return nullptr;
    }

    auto param = *it;
    if (param->compound_value() == nullptr || param->compound_value()->value() == nullptr) {
        return nullptr;
    }

    return param->compound_value()->value();
}

template <typename T>
bool ExtractCodecSpecificConfig(
        const flatbuffers::Vector<flatbuffers::Offset<le_audio::CodecSpecificConfiguration>>*
                flat_codec_specific_params,
        le_audio::CodecSpecificLtvGenericTypes type, T& out_val) {
    static_assert(std::is_arithmetic_v<T>,
                  "ExtractCodecSpecificConfig: T must be an arithmetic type");

    auto* value_vec = GetCodecSpecificParamValue(flat_codec_specific_params, type);
    if (value_vec == nullptr) {
        return false;
    }

    uint8_t byte_size;
    switch (type) {
        case le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_SAMPLING_FREQUENCY:
        case le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_FRAME_DURATION:
        case le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_CODEC_FRAME_BLOCKS_PER_SDU:
            byte_size = 1;
            break;
        case le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_OCTETS_PER_CODEC_FRAME:
            byte_size = 2;
            break;
        case le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_AUDIO_CHANNEL_ALLOCATION:
            byte_size = 4;
            break;
        default:
            LOG(ERROR) << __func__
                       << ": Unknown or non-scalar LTV type: " << static_cast<int>(type);
            return false;
    }
    if (sizeof(T) < byte_size) {
        LOG(ERROR) << __func__ << ": Type T size (" << sizeof(T) << ") is too small for LTV width ("
                   << static_cast<int>(byte_size) << ") for type " << static_cast<int>(type)
                   << ". Truncation prevented.";
        return false;
    }

    if (value_vec->size() < byte_size) {
        LOG(WARNING) << __func__ << ": Buffer size (" << value_vec->size()
                     << ") too small for type " << static_cast<int>(type) << " (expected "
                     << static_cast<int>(byte_size) << ")";
        return false;
    }

    const uint8_t* ptr = value_vec->data();
    if (byte_size == 1) {
        uint8_t v;
        STREAM_TO_UINT8(v, ptr);
        out_val = static_cast<T>(v);
    } else if (byte_size == 2) {
        uint16_t v;
        STREAM_TO_UINT16(v, ptr);
        out_val = static_cast<T>(v);
    } else if (byte_size == 4) {
        uint32_t v;
        STREAM_TO_UINT32(v, ptr);
        out_val = static_cast<T>(v);
    } else {
        LOG(WARNING) << __func__ << ": Unsupported size";
        return false;
    }

    return true;
}

LeAudioAseConfiguration::TargetLatency ToAidlTargetLatency(
        le_audio::AudioSetConfigurationTargetLatency latency) {
    switch (latency) {
        case le_audio::AudioSetConfigurationTargetLatency::
                AudioSetConfigurationTargetLatency_BALANCED_RELIABILITY:
            return LeAudioAseConfiguration::TargetLatency::BALANCED_LATENCY_RELIABILITY;
        case le_audio::AudioSetConfigurationTargetLatency::
                AudioSetConfigurationTargetLatency_HIGH_RELIABILITY:
            return LeAudioAseConfiguration::TargetLatency::HIGHER_RELIABILITY;
        case le_audio::AudioSetConfigurationTargetLatency::AudioSetConfigurationTargetLatency_LOW:
            return LeAudioAseConfiguration::TargetLatency::LOWER;
        default:
            return LeAudioAseConfiguration::TargetLatency::UNDEFINED;
    }
}

bool IsOpusHiResCodec(const LeAudioAseConfiguration& ase) {
    if (!ase.codecId.has_value() || ase.codecId->getTag() != CodecId::vendor ||
        ase.codecId->get<CodecId::vendor>() != opus_codec) {
        return false;
    }

    return std::any_of(
            ase.codecConfiguration.begin(), ase.codecConfiguration.end(), [](const auto& ltv) {
                return ltv.getTag() == CodecSpecificConfigurationLtv::samplingFrequency &&
                       ltv.template get<CodecSpecificConfigurationLtv::samplingFrequency>() ==
                               CodecSpecificConfigurationLtv::SamplingFrequency::HZ96000;
            });
}

bool IsDsaHeadTrackingCodec(const LeAudioAseConfiguration& ase) {
    return ase.codecId.has_value() && ase.codecId->getTag() == CodecId::vendor &&
           ase.codecId->get<CodecId::vendor>() == dsa_headtracker_codec;
}

bool IsLowLatencyConfiguration(const AseDirectionConfiguration& cfg) {
    return cfg.aseConfiguration.targetLatency == LeAudioAseConfiguration::TargetLatency::LOWER;
}

bool IsAbrConfiguration(const AseDirectionConfiguration& cfg) {
    return cfg.qosConfiguration.has_value() &&
           cfg.qosConfiguration->maxSduForAbrCodec.has_value() &&
           !cfg.qosConfiguration->maxSduForAbrCodec->empty();
}

// Comparing if 2 AseDirectionConfiguration is asymmetrical.
bool IsAseConfigurationAsymmetrical(const AseDirectionConfiguration& cfg_a,
                                    const AseDirectionConfiguration& cfg_b) {
    auto get_sampling_frequency = [](const AseDirectionConfiguration& cfg) {
        for (const auto& ltv : cfg.aseConfiguration.codecConfiguration) {
            if (ltv.getTag() == CodecSpecificConfigurationLtv::samplingFrequency) {
                return ltv.get<CodecSpecificConfigurationLtv::samplingFrequency>();
            }
        }
        return CodecSpecificConfigurationLtv::SamplingFrequency::HZ8000;  // Default
    };

    return get_sampling_frequency(cfg_a) != get_sampling_frequency(cfg_b);
}

bool LoadFileAndParse(flatbuffers::Parser& parser, const ConfigurationSetFile& files) {
    std::string schema_binary, content_binary;
    if (!flatbuffers::LoadFile(files.schema, true, &schema_binary)) {
        LOG(ERROR) << __func__ << ": Failed to load schema: " << files.schema;
        return false;
    }
    if (!parser.Deserialize(reinterpret_cast<const uint8_t*>(schema_binary.c_str()),
                            schema_binary.length())) {
        LOG(ERROR) << __func__ << ": Failed to deserialize schema: " << files.schema;
        return false;
    }
    if (!flatbuffers::LoadFile(files.content, false, &content_binary)) {
        LOG(ERROR) << __func__ << ": Failed to load json file: " << files.content;
        return false;
    }
    LOG(INFO) << __func__ << ": Loaded json file: " << files.content;
    return parser.Parse(content_binary.c_str());
}

const le_audio::CodecConfiguration* GetCodecConfig(
        const le_audio::AudioSetConfiguration* flat_cfg,
        const std::map<std::string_view, const le_audio::CodecConfiguration*>& codec_cfgs) {
    if (flat_cfg->codec_config_name() == nullptr) {
        LOG(ERROR) << "codec_config_name cannot be null";
        return nullptr;
    }

    auto it = codec_cfgs.find(flat_cfg->codec_config_name()->string_view());
    if (it == codec_cfgs.end() || it->second->subconfigurations() == nullptr) {
        LOG(ERROR) << "No codec config matching key "
                   << flat_cfg->codec_config_name()->string_view() << " found";
        return nullptr;
    }
    return it->second;
}

std::optional<std::pair<const le_audio::QosConfiguration*, const le_audio::QosConfiguration*>>
GetQosConfig(const le_audio::AudioSetConfiguration* flat_cfg,
             const std::map<std::string_view, const le_audio::QosConfiguration*>& qos_cfgs) {
    const auto* qos_names = flat_cfg->qos_config_name();
    const std::string_view qos_sink_key = (qos_names != nullptr && qos_names->size() > 0)
                                                  ? qos_names->Get(0)->string_view()
                                                  : kDefaultQos;
    const std::string_view qos_source_key = (qos_names != nullptr && qos_names->size() > 1)
                                                    ? qos_names->Get(1)->string_view()
                                                    : qos_sink_key;

    auto get_qos_cfg = [&](std::string_view key,
                           const char* type) -> const le_audio::QosConfiguration* {
        auto it = qos_cfgs.find(key);
        if (it == qos_cfgs.end()) {
            LOG(ERROR) << "No valid " << type << " qos config matching key " << std::string(key)
                       << " found";
            return nullptr;
        }
        return it->second;
    };

    const auto* qos_sink_cfg = get_qos_cfg(qos_sink_key, "sink");
    if (qos_sink_cfg == nullptr) {
        return std::nullopt;
    }

    const auto* qos_source_cfg =
            (qos_source_key == qos_sink_key) ? qos_sink_cfg : get_qos_cfg(qos_source_key, "source");
    if (qos_source_cfg == nullptr) {
        return std::nullopt;
    }

    return std::make_pair(qos_sink_cfg, qos_source_cfg);
}

const le_audio::LeAudioUpdateLatencySetting* GetLatencyConfig(
        const le_audio::AudioSetConfiguration* flat_cfg,
        const std::map<std::string_view, const le_audio::LeAudioUpdateLatencySetting*>&
                latency_cfgs) {
    if (flat_cfg->latency_setting_name() == nullptr) {
        return nullptr;
    }

    auto it = latency_cfgs.find(flat_cfg->latency_setting_name()->string_view());
    if (it == latency_cfgs.end()) {
        LOG(ERROR) << __func__ << ": No latency setting matching key "
                   << flat_cfg->latency_setting_name()->string_view() << " found for configuration "
                   << flat_cfg->name()->c_str();
        return nullptr;
    }
    return it->second;
}

}  // namespace

/* Implementation */

std::vector<std::pair<std::string, LeAudioAseConfigurationSetting>>
AudioSetConfigurationProviderJson::GetLeAudioAseConfigurationSettings() {
    AudioSetConfigurationProviderJson::LoadAudioSetConfigurationProviderJson();
    return ase_configuration_settings_;
}

void AudioSetConfigurationProviderJson::LoadAudioSetConfigurationProviderJson() {
    if (ase_configs_.empty() || ase_configuration_settings_.empty()) {
        ase_configuration_settings_.clear();
        ase_configs_.clear();
        auto loaded = LoadConfigurationSetFile(kLeAudioSetConfigs, kLeAudioSetScenarios,
                                               CodecLocation::ADSP);
        if (!loaded) {
            LOG(ERROR) << ": Unable to load le audio set configuration files.";
        }
    } else {
        LOG(INFO) << ": Reusing loaded le audio set configuration";
    }
}

std::vector<CodecSpecificConfigurationLtv>
AudioSetConfigurationProviderJson::PopulateCodecConfiguration(
        const flatbuffers::Vector<flatbuffers::Offset<le_audio::CodecSpecificConfiguration>>*
                flat_codec_specific_params,
        uint8_t ase_channel_cnt, std::optional<CodecId> codec_id) {
    std::vector<CodecSpecificConfigurationLtv> codec_configs;
    if (flat_codec_specific_params == nullptr) {
        return codec_configs;
    }

    uint8_t sampling_frequency = 0;
    ExtractCodecSpecificConfig(flat_codec_specific_params,
                               le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_SAMPLING_FREQUENCY,
                               sampling_frequency);

    uint8_t frame_duration = 0;
    ExtractCodecSpecificConfig(flat_codec_specific_params,
                               le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_FRAME_DURATION,
                               frame_duration);

    uint32_t audio_channel_allocation = 0;
    ExtractCodecSpecificConfig(
            flat_codec_specific_params,
            le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_AUDIO_CHANNEL_ALLOCATION,
            audio_channel_allocation);

    uint16_t octets_per_codec_frame = 0;
    ExtractCodecSpecificConfig(
            flat_codec_specific_params,
            le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_OCTETS_PER_CODEC_FRAME,
            octets_per_codec_frame);

    uint8_t codec_frames_blocks_per_sdu = 0;
    ExtractCodecSpecificConfig(
            flat_codec_specific_params,
            le_audio::CodecSpecificLtvGenericTypes_SUPPORTED_CODEC_FRAME_BLOCKS_PER_SDU,
            codec_frames_blocks_per_sdu);

    if (auto it = sampling_freq_map.find(sampling_frequency); it != sampling_freq_map.end()) {
        codec_configs.push_back(it->second);
    }
    if (auto it = frame_duration_map.find(frame_duration); it != frame_duration_map.end()) {
        codec_configs.push_back(it->second);
    }

    // Audio Channel Allocation (including hack logic)
    using Allocation = CodecSpecificConfigurationLtv::AudioChannelAllocation;
    uint32_t bitmask;
    if (ase_channel_cnt == 1) {
        auto tag = codec_id.value_or(CodecId::Core::LC3).getTag();
        bitmask = (tag == CodecId::vendor) ? Allocation::FRONT_LEFT : Allocation::FRONT_CENTER;
    } else {
        bitmask = Allocation::FRONT_LEFT | Allocation::FRONT_RIGHT;
    }
    Allocation allocation;
    allocation.bitmask = bitmask;
    codec_configs.push_back(allocation);

    auto octet_structure = CodecSpecificConfigurationLtv::OctetsPerCodecFrame();
    octet_structure.value = octets_per_codec_frame;
    codec_configs.push_back(octet_structure);

    auto frame_sdu_structure = CodecSpecificConfigurationLtv::CodecFrameBlocksPerSDU();
    frame_sdu_structure.value = codec_frames_blocks_per_sdu;
    codec_configs.push_back(frame_sdu_structure);

    return codec_configs;
}

std::optional<LeAudioAseConfiguration> AudioSetConfigurationProviderJson::PopulateAseConfiguration(
        const le_audio::AudioSetSubConfiguration* flat_subconfig,
        const le_audio::QosConfiguration* qos_cfg) {
    if (flat_subconfig == nullptr || qos_cfg == nullptr) {
        LOG(ERROR) << __func__ << ": flat_subconfig or qos_cfg is null";
        return std::nullopt;
    }

    LeAudioAseConfiguration ase;
    ase.targetLatency = ToAidlTargetLatency(qos_cfg->target_latency());
    ase.targetPhy = Phy::TWO_M;

    // Making CodecId
    const auto* codec_id = flat_subconfig->codec_id();
    if (codec_id != nullptr) {
        if (codec_id->coding_format() == static_cast<uint8_t>(CodecId::Core::LC3)) {
            ase.codecId = CodecId::Core::LC3;
        } else {
            CodecId::Vendor vendor_codec;
            vendor_codec.codecId = codec_id->vendor_codec_id();
            vendor_codec.id = codec_id->vendor_company_id();
            ase.codecId = vendor_codec;
        }
    }

    // Codec configuration data
    ase.codecConfiguration = PopulateCodecConfiguration(
            flat_subconfig->codec_configuration(), flat_subconfig->ase_channel_cnt(), ase.codecId);

    // Populate vendorCodecConfiguration using the correct LTV
    ase.vendorCodecConfiguration = PopulateVendorCodecConfiguration(ase);

    return ase;
}

std::optional<LeAudioAseQosConfiguration>
AudioSetConfigurationProviderJson::PopulateAseQosConfiguration(
        const le_audio::QosConfiguration* qos_cfg,
        const flatbuffers::Vector<uint16_t>* flat_max_sdu_for_abr,
        const LeAudioAseConfiguration& ase, uint8_t ase_channel_cnt) {
    if (qos_cfg == nullptr) {
        LOG(ERROR) << __func__ << ": qos_cfg is null";
        return std::nullopt;
    }

    LeAudioAseQosConfiguration qos;
    using Ltv = CodecSpecificConfigurationLtv;

    int frame_blocks = 1;
    std::optional<int> octets = std::nullopt;
    std::optional<int> duration_us = std::nullopt;

    for (const auto& cfg_ltv : ase.codecConfiguration) {
        switch (cfg_ltv.getTag()) {
            case Ltv::codecFrameBlocksPerSDU:
                frame_blocks = cfg_ltv.get<Ltv::codecFrameBlocksPerSDU>().value;
                break;
            case Ltv::frameDuration:
                switch (cfg_ltv.get<Ltv::frameDuration>()) {
                    case Ltv::FrameDuration::US7500:
                        duration_us = 7500;
                        break;
                    case Ltv::FrameDuration::US10000:
                        duration_us = 10000;
                        break;
                    case Ltv::FrameDuration::US20000:
                        duration_us = 20000;
                        break;
                    default:
                        break;
                }
                break;
            case Ltv::octetsPerCodecFrame:
                octets = cfg_ltv.get<Ltv::octetsPerCodecFrame>().value;
                break;
            default:
                break;
        }
    }

    // Populate maxSdu
    if (octets.has_value()) {
        bool is_vendor = (ase.codecId.has_value() && ase.codecId->getTag() == CodecId::vendor);
        int multiplier = is_vendor ? 1 : ase_channel_cnt;
        qos.maxSdu = multiplier * octets.value() * frame_blocks;
    }

    // Populate sduIntervalUs
    if (duration_us.has_value()) {
        qos.sduIntervalUs = duration_us.value() * frame_blocks;
    }

    qos.maxTransportLatencyMs = qos_cfg->max_transport_latency();
    qos.retransmissionNum = qos_cfg->retransmission_number();

    if (com::android::btaudio::hal::flags::leaudio_iso_parameter_update() &&
        flat_max_sdu_for_abr != nullptr && flat_max_sdu_for_abr->size() > 0) {
        std::vector<int32_t> max_sdu_for_abr;
        max_sdu_for_abr.reserve(flat_max_sdu_for_abr->size());
        for (uint16_t val : *flat_max_sdu_for_abr) {
            max_sdu_for_abr.push_back(static_cast<int32_t>(val));
        }
        qos.maxSduForAbrCodec = std::move(max_sdu_for_abr);
    }

    return qos;
}

std::optional<std::vector<uint8_t>>
AudioSetConfigurationProviderJson::PopulateVendorCodecConfiguration(
        const LeAudioAseConfiguration& ase) {
    if (!ase.codecId.has_value() || ase.codecId->getTag() != CodecId::vendor) {
        return std::nullopt;
    }

    std::vector<uint8_t> codec_config;
    codec_config.reserve(kVendorCodecConfigReservation);

    // Helper lambda to handle mapped types
    auto push_mapped = [&](uint8_t sub_opcode, const auto& map, const auto& key) {
        if (auto it = map.find(key); it != map.end()) {
            codec_config.push_back(kCodecConfigOpcode);
            codec_config.push_back(sub_opcode);
            codec_config.push_back(it->second);
        }
    };

    // Helper lambda to handle multi-byte values
    auto push_bytes = [&](uint8_t opcode, uint8_t sub_opcode, uint32_t val, int len) {
        codec_config.push_back(opcode);
        codec_config.push_back(sub_opcode);
        for (int i = 0; i < len; ++i) {
            codec_config.push_back((val >> (i * 8)) & 0xff);
        }
    };

    using Ltv = CodecSpecificConfigurationLtv;
    for (const auto& ltv : ase.codecConfiguration) {
        switch (ltv.getTag()) {
            case Ltv::samplingFrequency:
                push_mapped(kSamplingFrequencySubOpcode, sampling_rate_ltv_to_codec_cfg_map,
                            ltv.get<Ltv::samplingFrequency>());
                break;
            case Ltv::frameDuration:
                push_mapped(kFrameDurationSubOpcode, frame_duration_ltv_to_codec_cfg_map,
                            ltv.get<Ltv::frameDuration>());
                break;
            case Ltv::audioChannelAllocation:
                push_bytes(kAudioChannelAllocationOpcode, kAudioChannelAllocationSubOpcode,
                           ltv.get<Ltv::audioChannelAllocation>().bitmask, 4);
                break;
            case Ltv::octetsPerCodecFrame:
                push_bytes(kOctetsPerCodecFrameOpcode, kOctetsPerCodecFrameSubOpcode,
                           ltv.get<Ltv::octetsPerCodecFrame>().value, 2);
                break;
            case Ltv::codecFrameBlocksPerSDU:
                codec_config.push_back(kCodecConfigOpcode);
                codec_config.push_back(kFrameBlocksPerSDUSubOpcode);
                codec_config.push_back(ltv.get<Ltv::codecFrameBlocksPerSDU>().value);
                break;
            default:
                break;
        }
    }
    return codec_config;
}

std::optional<AseConfig> AudioSetConfigurationProviderJson::PopulateAseConfigsFromFlat(
        const le_audio::AudioSetConfiguration* flat_cfg,
        const std::map<std::string_view, const le_audio::CodecConfiguration*>& codec_cfgs,
        const std::map<std::string_view, const le_audio::QosConfiguration*>& qos_cfgs,
        const std::map<std::string_view, const le_audio::LeAudioUpdateLatencySetting*>&
                latency_cfgs,
        CodecLocation location) {
    if (flat_cfg == nullptr) {
        LOG(ERROR) << "flat_cfg cannot be null";
        return std::nullopt;
    }

    const auto* codec_cfg = GetCodecConfig(flat_cfg, codec_cfgs);
    if (codec_cfg == nullptr) {
        return std::nullopt;
    }

    auto qos_cfg_pair = GetQosConfig(flat_cfg, qos_cfgs);
    if (!qos_cfg_pair.has_value()) {
        return std::nullopt;
    }

    const auto* qos_sink_cfg = qos_cfg_pair->first;
    const auto* qos_source_cfg = qos_cfg_pair->second;

    AseConfig result;
    /* Load subconfigurations */
    for (auto subconfig : *codec_cfg->subconfigurations()) {
        const auto* qos_cfg =
                (subconfig->direction() == kLeAudioDirectionSink) ? qos_sink_cfg : qos_source_cfg;

        AseDirectionConfiguration config;

        // Translate into LeAudioAseConfiguration directly into config member
        auto ase_cfg = PopulateAseConfiguration(subconfig, qos_cfg);
        if (!ase_cfg.has_value()) {
            continue;
        }
        config.aseConfiguration = std::move(ase_cfg.value());

        // Translate into LeAudioAseQosConfiguration directly into config member
        auto qos_cfg_aidl =
                PopulateAseQosConfiguration(qos_cfg, subconfig->max_sdu_for_abr(),
                                            config.aseConfiguration, subconfig->ase_channel_cnt());
        if (!qos_cfg_aidl.has_value()) {
            continue;
        }
        config.qosConfiguration = std::move(qos_cfg_aidl.value());

        // Populate the correct datapath.
        config.dataPathConfiguration = PopulateDatapath(location, config.aseConfiguration);

        auto& directionAseConfiguration =
                (subconfig->direction() == kLeAudioDirectionSink) ? result.sink : result.source;

        // Put the same setting again.
        auto ase_cnt = subconfig->ase_cnt();
        if (ase_cnt == 2) {
            directionAseConfiguration.push_back(config);
        }
        directionAseConfiguration.emplace_back(std::move(config));
    }

    if (com::android::btaudio::hal::flags::leaudio_iso_parameter_update()) {
        const auto* flat_latency_cfg = GetLatencyConfig(flat_cfg, latency_cfgs);
        result.latency_setting = PopulateLatencySetting(flat_latency_cfg);
    }

    UpdateConfigurationFlags(result);

    if (result.source.empty() && result.sink.empty()) {
        return std::nullopt;
    }

    LOG(INFO) << __func__ << ": Audio set config - " << flat_cfg->name()->c_str()
              << ": codec config: " << flat_cfg->codec_config_name()->c_str()
              << ", qos_sink: " << qos_sink_cfg->name()->c_str()
              << ", qos_source: " << qos_source_cfg->name()->c_str() << ", latency_setting: "
              << (flat_cfg->latency_setting_name() != nullptr
                          ? flat_cfg->latency_setting_name()->c_str()
                          : "None");

    return result;
}

std::optional<LeAudioUpdateLatencySetting>
AudioSetConfigurationProviderJson::PopulateLatencySetting(
        const le_audio::LeAudioUpdateLatencySetting* flat_latency_cfg) {
    if (flat_latency_cfg == nullptr) {
        return std::nullopt;
    }

    LeAudioUpdateLatencySetting latency_setting;
    latency_setting.defaultSuggestedLatencyMs = flat_latency_cfg->default_suggested_latency_ms();

    const auto* flat_rules = flat_latency_cfg->suggested_latency_rules();
    if (flat_rules != nullptr) {
        latency_setting.suggestedLatencyRules.emplace();
        for (const auto* rule : *flat_rules) {
            LeAudioUpdateLatencySetting::SuggestedLatencyRule aidl_rule;
            aidl_rule.suggestedLatencyMs = rule->suggested_latency_ms();
            aidl_rule.configChangeConditionFlags.bitmask = rule->config_change_condition_bitmask();
            latency_setting.suggestedLatencyRules->push_back(std::move(aidl_rule));
        }
    }

    return latency_setting;
}

LeAudioDataPathConfiguration AudioSetConfigurationProviderJson::PopulateDatapath(
        const CodecLocation& location, const LeAudioAseConfiguration& ase) {
    LeAudioDataPathConfiguration path;
    // Move codecId to iso data path
    if (ase.codecId.has_value()) {
        path.isoDataPathConfiguration.codecId = ase.codecId.value();
    }

    // Specific vendor datapath logic
    if (IsOpusHiResCodec(ase)) {
        path.isoDataPathConfiguration.isTransparent = true;
        path.dataPathId = kIsoDataPathHciLinkFeedback;
        return path;
    }

    // DSA 2.0 DSA_SW data path logic
    if (IsDsaHeadTrackingCodec(ase)) {
        path.isoDataPathConfiguration.isTransparent = true;
        path.dataPathId = kIsoDataPathHci;
        return path;
    }

    // Translate location to data path id
    switch (location) {
        case CodecLocation::ADSP:
            path.isoDataPathConfiguration.isTransparent = true;
            if (com::android::btaudio::hal::flags::leaudio_bidirectional_sw_offload() &&
                ::android::base::GetBoolProperty(kPropertyLc3SwOffload, false) &&
                ase.codecId.has_value() && ase.codecId.value().getTag() == CodecId::core &&
                ase.codecId.value().get<CodecId::core>() == CodecId::Core::LC3) {
                path.dataPathId = kIsoDataPathHciLinkFeedback;
            } else {
                path.dataPathId = kIsoDataPathPlatformDefault;
            }
            break;
        case CodecLocation::HOST:
            path.isoDataPathConfiguration.isTransparent = true;
            path.dataPathId = kIsoDataPathHci;
            break;
        case CodecLocation::CONTROLLER:
            path.isoDataPathConfiguration.isTransparent = false;
            path.dataPathId = kIsoDataPathPlatformDefault;
            break;
        default:
            path.isoDataPathConfiguration.isTransparent = true;
            path.dataPathId = kIsoDataPathHci;
            break;
    }
    return path;
}

void AudioSetConfigurationProviderJson::UpdateConfigurationFlags(AseConfig& result) {
    auto any_match = [](const std::vector<std::optional<AseDirectionConfiguration>>& configs,
                        auto predicate) {
        return std::any_of(configs.begin(), configs.end(),
                           [&](const auto& cfg) { return cfg.has_value() && predicate(*cfg); });
    };

    if (any_match(result.sink, IsLowLatencyConfiguration) ||
        any_match(result.source, IsLowLatencyConfiguration)) {
        result.flags.bitmask |= ConfigurationFlags::LOW_LATENCY;
    }

    // Check if it's an asymmetric configuration
    const size_t check_count = std::min(result.sink.size(), result.source.size());
    for (size_t i = 0; i < check_count; ++i) {
        const auto& sink_cfg = result.sink[i];
        const auto& src_cfg = result.source[i];

        if (sink_cfg.has_value() && src_cfg.has_value()) {
            if (IsAseConfigurationAsymmetrical(*sink_cfg, *src_cfg)) {
                result.flags.bitmask |= ConfigurationFlags::ALLOW_ASYMMETRIC_CONFIGURATIONS;
                break;
            }
        }
    }

    // Check all the source configuration for DSA 2.0 headtracking codec
    if (any_match(result.source,
                  [](const auto& cfg) { return IsDsaHeadTrackingCodec(cfg.aseConfiguration); })) {
        result.flags.bitmask |= ConfigurationFlags::SPATIAL_AUDIO;
    }

    if (result.latency_setting.has_value()) {
        result.flags.bitmask |= ConfigurationFlags::ISO_PARAMETER_UPDATE;
    }

    if (com::android::btaudio::hal::flags::leaudio_iso_parameter_update() &&
        (any_match(result.sink, IsAbrConfiguration) ||
         any_match(result.source, IsAbrConfiguration))) {
        result.flags.bitmask |= ConfigurationFlags::ADAPTER_BIT_RATE;
    }
}

bool AudioSetConfigurationProviderJson::LoadConfigurationsFromFiles(
        const ConfigurationSetFile& files, CodecLocation location) {
    flatbuffers::Parser parser;
    if (!LoadFileAndParse(parser, files)) {
        return false;
    }

    auto configurations_root =
            le_audio::GetAudioSetConfigurations(parser.builder_.GetBufferPointer());
    if (!configurations_root) {
        return false;
    }

    auto flat_codec_configs = configurations_root->codec_configurations();
    if (!flat_codec_configs || flat_codec_configs->size() == 0) {
        return false;
    }

    std::map<std::string_view, const le_audio::CodecConfiguration*> codec_cfgs;
    for (const auto& flat_codec_cfg : *flat_codec_configs) {
        codec_cfgs[flat_codec_cfg->name()->string_view()] = flat_codec_cfg;
    }
    LOG(INFO) << __func__ << ": Loaded " << codec_cfgs.size() << " codec configurations";

    auto flat_qos_configs = configurations_root->qos_configurations();
    if (!flat_qos_configs || flat_qos_configs->size() == 0) {
        return false;
    }

    std::map<std::string_view, const le_audio::QosConfiguration*> qos_cfgs;
    for (const auto& flat_qos_cfg : *flat_qos_configs) {
        qos_cfgs[flat_qos_cfg->name()->string_view()] = flat_qos_cfg;
    }
    LOG(INFO) << __func__ << ": Loaded " << qos_cfgs.size() << " qos configurations";

    auto flat_latency_configs = configurations_root->latency_settings();
    std::map<std::string_view, const le_audio::LeAudioUpdateLatencySetting*> latency_cfgs;
    if (flat_latency_configs != nullptr) {
        for (const auto& flat_latency_cfg : *flat_latency_configs) {
            latency_cfgs[flat_latency_cfg->name()->string_view()] = flat_latency_cfg;
        }
    }
    LOG(INFO) << __func__ << ": Loaded " << latency_cfgs.size() << " latency settings";

    auto flat_configs = configurations_root->configurations();
    if (!flat_configs || flat_configs->size() == 0) {
        return false;
    }

    LOG(INFO) << __func__ << ": Loaded " << flat_configs->size() << " configurations";
    for (const auto& flat_cfg : *flat_configs) {
        if (flat_cfg->name() == nullptr) {
            continue;
        }

        auto config_data =
                PopulateAseConfigsFromFlat(flat_cfg, codec_cfgs, qos_cfgs, latency_cfgs, location);
        if (config_data.has_value()) {
            ase_configs_.insert_or_assign(flat_cfg->name()->str(), std::move(config_data.value()));
        }
    }

    return true;
}

bool AudioSetConfigurationProviderJson::LoadScenariosFromFiles(const ConfigurationSetFile& files) {
    flatbuffers::Parser parser;
    if (!LoadFileAndParse(parser, files)) {
        return false;
    }

    auto scenarios_root = le_audio::GetAudioSetScenarios(parser.builder_.GetBufferPointer());
    if (!scenarios_root) {
        return false;
    }

    auto flat_scenarios = scenarios_root->scenarios();
    if (!flat_scenarios || flat_scenarios->size() == 0) {
        return false;
    }

    LOG(INFO) << __func__ << ": Loaded " << flat_scenarios->size() << " scenarios";
    // Define contexts
    static const AudioContext media_context = {
            .bitmask = (AudioContext::ALERTS | AudioContext::INSTRUCTIONAL |
                        AudioContext::NOTIFICATIONS | AudioContext::EMERGENCY_ALARM |
                        AudioContext::UNSPECIFIED | AudioContext::MEDIA |
                        AudioContext::SOUND_EFFECTS)};
    static const AudioContext conversational_context = {
            .bitmask = (AudioContext::RINGTONE_ALERTS | AudioContext::CONVERSATIONAL)};
    static const AudioContext live_context = {.bitmask = AudioContext::LIVE_AUDIO};
    static const AudioContext game_context = {.bitmask = AudioContext::GAME};
    static const AudioContext voice_assistants_context = {.bitmask =
                                                                  AudioContext::VOICE_ASSISTANTS};

    static const std::map<std::string_view, AudioContext> scenario_to_context = {
            {"Media", media_context},
            {"Conversational", conversational_context},
            {"Live", live_context},
            {"Game", game_context},
            {"VoiceAssistants", voice_assistants_context},
    };

    for (const auto& scenario : *flat_scenarios) {
        if (!scenario->configurations() || !scenario->name()) {
            continue;
        }

        LOG(INFO) << "  " << scenario->name()->c_str();
        std::string_view scenario_name = scenario->name()->string_view();
        auto context_it = scenario_to_context.find(scenario_name);
        AudioContext context =
                (context_it != scenario_to_context.end()) ? context_it->second : AudioContext{};

        for (const auto& config_name_fb : *scenario->configurations()) {
            LOG(INFO) << "    - " << config_name_fb->c_str();
            std::string_view config_name = config_name_fb->string_view();
            auto configuration_it = ase_configs_.find(config_name);
            if (configuration_it == ase_configs_.end()) {
                continue;
            }

            const auto& configuration = configuration_it->second;
            LeAudioAseConfigurationSetting setting = {
                    .audioContext = context,
                    .sinkAseConfiguration = configuration.sink,
                    .sourceAseConfiguration = configuration.source,
                    .flags = configuration.flags,
                    .latencySetting = configuration.latency_setting,
            };
            ase_configuration_settings_.emplace_back(std::string(config_name), std::move(setting));
        }
    }

    return true;
}

bool AudioSetConfigurationProviderJson::LoadConfigurationSetFile(
        const std::vector<ConfigurationSetFile>& config_files,
        const std::vector<ConfigurationSetFile>& scenario_files, CodecLocation location) {
    bool is_success = false;
    for (const auto& file : config_files) {
        if ((is_success = LoadConfigurationsFromFiles(file, location))) {
            break;
        }
    }

    if (!is_success) {
        return false;
    }

    for (const auto& file : scenario_files) {
        if (LoadScenariosFromFiles(file)) {
            return true;
        }
    }
    return false;
}

}  // namespace audio
}  // namespace bluetooth
}  // namespace hardware
}  // namespace android
}  // namespace aidl
