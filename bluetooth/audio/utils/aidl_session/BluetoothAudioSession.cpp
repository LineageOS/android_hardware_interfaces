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

#include <sys/types.h>

#include <bitset>
#include <cstdint>
#include <optional>

#include "aidl/android/hardware/bluetooth/audio/ChannelMode.h"
#include "aidl/android/hardware/bluetooth/audio/CodecId.h"
#include "aidl/android/hardware/bluetooth/audio/CodecSpecificConfigurationLtv.h"
#include "aidl/android/hardware/bluetooth/audio/CodecType.h"
#include "aidl/android/hardware/bluetooth/audio/OpusConfiguration.h"
#define LOG_TAG "BTAudioSessionAidl"

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android/binder_manager.h>
#include <com_android_btaudio_hal_flags.h>
#include <hardware/audio.h>
#include "BluetoothAudioSession.h"
#include "BluetoothAudioSwOffload.h"
#include "BluetoothAudioType.h"
#include "a2dp/A2dpOffloadCodecSbc.h"

namespace aidl {
namespace android {
namespace hardware {
namespace bluetooth {
namespace audio {

static constexpr int kFmqSendTimeoutMs = 1000;     // 1000 ms timeout for sending
static constexpr int kFmqReceiveTimeoutMs = 1000;  // 1000 ms timeout for receiving
static constexpr int kWritePollMs = 5;             // polled non-blocking interval
static constexpr int kReadPollMs = 5;              // polled non-blocking interval
static constexpr int kFrameDurationUs = 20000;     // A2DP frame duration

constexpr char kPropertySwOffload[] = "persist.vendor.audio.sw_offload";
constexpr char kPropertyLc3SwOffload[] = "persist.bluetooth.leaudio_sw_offload.lc3.enabled";
constexpr char kEnableA2dpCodecExtensibility[] = "persist.vendor.audio.a2dp_codec_extensibility";

static std::string toString(const std::vector<LatencyMode>& latencies) {
    std::stringstream latencyModesStr;
    for (LatencyMode mode : latencies) {
        latencyModesStr << " " << toString(mode);
    }
    return latencyModesStr.str();
}

BluetoothAudioSession::BluetoothAudioSession(const SessionType& session_type)
    : session_type_(session_type),
      stack_iface_(nullptr),
      data_mq_(nullptr),
      fmq_write_timeout_ms_(IsHfpSoftwareSession(session_type) ? 0 : kFmqSendTimeoutMs),
      fmq_read_timeout_ms_(IsHfpSoftwareSession(session_type) ? 0 : kFmqReceiveTimeoutMs) {}

/***
 *
 * Callback methods
 *
 ***/

void BluetoothAudioSession::OnSessionStarted(const std::shared_ptr<IBluetoothAudioPort> stack_iface,
                                             const DataMQDesc* mq_desc,
                                             const AudioConfiguration& audio_config,
                                             const std::vector<LatencyMode>& latency_modes) {
    if (!com::android::btaudio::hal::flags::audio_session_cb_deadlock_guard()) {
        std::lock_guard<std::recursive_mutex> guard(mutex_);
        if (stack_iface == nullptr) {
            LOG(ERROR) << __func__ << " - SessionType=" << toString(session_type_)
                       << ", IBluetoothAudioPort Invalid";
        } else if (!UpdateAudioConfig(audio_config)) {
            LOG(ERROR) << __func__ << " - SessionType=" << toString(session_type_)
                       << ", AudioConfiguration=" << audio_config.toString() << " Invalid";
        } else if (!UpdateDataPath(mq_desc)) {
            LOG(ERROR) << __func__ << " - SessionType=" << toString(session_type_)
                       << " MqDescriptor Invalid";
            audio_config_ = nullptr;
        } else {
            stack_iface_ = stack_iface;
            latency_modes_ = latency_modes;
            LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_)
                      << " - All LatencyModes=" << toString(latency_modes)
                      << ", AudioConfiguration=" << audio_config.toString();
            ReportSessionStatus();
        }
        return;
    }
    bool is_ok = false;
    {
        std::lock_guard<std::recursive_mutex> guard(mutex_);
        if (stack_iface == nullptr) {
            LOG(ERROR) << __func__ << " - SessionType=" << toString(session_type_)
                       << ", IBluetoothAudioPort Invalid";
        } else if (!UpdateAudioConfig(audio_config)) {
            LOG(ERROR) << __func__ << " - SessionType=" << toString(session_type_)
                       << ", AudioConfiguration=" << audio_config.toString() << " Invalid";
        } else if (!UpdateDataPath(mq_desc)) {
            LOG(ERROR) << __func__ << " - SessionType=" << toString(session_type_)
                       << " MqDescriptor Invalid";
            audio_config_ = nullptr;
        } else {
            stack_iface_ = stack_iface;
            latency_modes_ = latency_modes;
            LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_)
                      << " - All LatencyModes=" << toString(latency_modes)
                      << ", AudioConfiguration=" << audio_config.toString();
            is_ok = true;
        }
    }
    if (is_ok) {
        ReportSessionStatus();
    }
}

void BluetoothAudioSession::OnSessionEnded() {
    if (!com::android::btaudio::hal::flags::audio_session_cb_deadlock_guard()) {
        std::lock_guard<std::recursive_mutex> guard(mutex_);
        bool toggled = IsSessionReadyInternal();
        LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_);
        audio_config_ = nullptr;
        stack_iface_ = nullptr;
        UpdateDataPath(nullptr);
        if (::android::base::GetBoolProperty(kPropertySwOffload, false)) {
            if (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
                session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
                LeAudioSwOffloadInstance::releaseSwOffload(session_type_);
            }
            if (session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
                A2dpSwOffloadInstance::releaseSwOffload();
            }
        }
        if (toggled) {
            ReportSessionStatus();
        }
        return;
    }
    bool toggled = false;
    {
        std::lock_guard<std::recursive_mutex> guard(mutex_);
        toggled = IsSessionReadyInternal();
        LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_);
        audio_config_ = nullptr;
        stack_iface_ = nullptr;
        UpdateDataPath(nullptr);
        if (::android::base::GetBoolProperty(kPropertySwOffload, false)) {
            if (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
                session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
                LeAudioSwOffloadInstance::releaseSwOffload(session_type_);
            }
            if (session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
                A2dpSwOffloadInstance::releaseSwOffload();
            }
        }
    }
    if (toggled) {
        ReportSessionStatus();
    }
}

/***
 *
 * Util methods
 *
 ***/

std::vector<CodecSpecificConfigurationLtv> getCodecConfigFromVendorCodecConfiguration(
        std::vector<uint8_t>& vendor_codec_config) {
    std::vector<CodecSpecificConfigurationLtv> codec_config;
    int i = 0;
    while (i < vendor_codec_config.size()) {
        auto opcode = vendor_codec_config[i++];
        auto subopcode = vendor_codec_config[i++];
        if (opcode == kCodecConfigOpcode) {
            if (subopcode == kSamplingFrequencySubOpcode) {
                auto p = codec_cfg_map_to_sampling_rate_ltv.find(vendor_codec_config[i++]);
                if (p != codec_cfg_map_to_sampling_rate_ltv.end()) {
                    codec_config.push_back(p->second);
                }
            } else if (subopcode == kFrameDurationSubOpcode) {
                auto p = codec_cfg_map_to_frame_duration_ltv.find(vendor_codec_config[i++]);
                if (p != codec_cfg_map_to_frame_duration_ltv.end()) {
                    codec_config.push_back(p->second);
                }
            } else if (subopcode == kFrameBlocksPerSDUSubOpcode) {
                auto frame_block = CodecSpecificConfigurationLtv::CodecFrameBlocksPerSDU();
                frame_block.value = vendor_codec_config[i++];
                codec_config.push_back(frame_block);
            }
        } else if (opcode == kAudioChannelAllocationOpcode) {
            auto allocation = CodecSpecificConfigurationLtv::AudioChannelAllocation();
            for (int b = 0; b < 4; ++b) {
                allocation.bitmask |= (vendor_codec_config[i++] << (b * 8));
            }
            codec_config.push_back(allocation);
        } else if (opcode == kOctetsPerCodecFrameOpcode) {
            auto octet = CodecSpecificConfigurationLtv::OctetsPerCodecFrame();
            for (int b = 0; b < 2; ++b) {
                octet.value |= (vendor_codec_config[i++] << (b * 8));
            }
            codec_config.push_back(octet);
        }
    }
    return codec_config;
}

struct ParsedCodecParameters {
    int sample_rate = 0;
    int frame_duration_us = 0;
    int octets_per_frame = 0;
    int blocks_per_sdu = 0;
};

ParsedCodecParameters parseCodecSpecificConfiguration(
        const std::vector<CodecSpecificConfigurationLtv>& codecConfiguration) {
    ParsedCodecParameters params;
    for (const auto& ltv : codecConfiguration) {
        if (ltv.getTag() == CodecSpecificConfigurationLtv::samplingFrequency) {
            auto p = sampling_rate_ltv_map.find(
                    ltv.get<CodecSpecificConfigurationLtv::samplingFrequency>());
            if (p != sampling_rate_ltv_map.end()) {
                params.sample_rate = p->second;
            }
        } else if (ltv.getTag() == CodecSpecificConfigurationLtv::frameDuration) {
            auto p = frame_duration_ltv_map.find(
                    ltv.get<CodecSpecificConfigurationLtv::frameDuration>());
            if (p != frame_duration_ltv_map.end()) {
                params.frame_duration_us = p->second;
            }
        } else if (ltv.getTag() == CodecSpecificConfigurationLtv::octetsPerCodecFrame) {
            params.octets_per_frame =
                    ltv.get<CodecSpecificConfigurationLtv::octetsPerCodecFrame>().value;
        } else if (ltv.getTag() == CodecSpecificConfigurationLtv::codecFrameBlocksPerSDU) {
            params.blocks_per_sdu =
                    ltv.get<CodecSpecificConfigurationLtv::codecFrameBlocksPerSDU>().value;
        }
    }
    return params;
}

OpusConfiguration getOpusConfigFromCodecConfig_Legacy(
        std::vector<CodecSpecificConfigurationLtv> codecConfiguration) {
    OpusConfiguration opus_config;
    opus_config.pcmBitDepth = 16;
    for (auto ltv : codecConfiguration) {
        if (ltv.getTag() == CodecSpecificConfigurationLtv::samplingFrequency) {
            auto p = sampling_rate_ltv_map.find(
                    ltv.get<CodecSpecificConfigurationLtv::samplingFrequency>());
            if (p != sampling_rate_ltv_map.end()) {
                opus_config.samplingFrequencyHz = p->second;
            }
        } else if (ltv.getTag() == CodecSpecificConfigurationLtv::frameDuration) {
            auto p = frame_duration_ltv_map.find(
                    ltv.get<CodecSpecificConfigurationLtv::frameDuration>());
            if (p != frame_duration_ltv_map.end()) {
                opus_config.frameDurationUs = p->second;
            }
        } else if (ltv.getTag() == CodecSpecificConfigurationLtv::octetsPerCodecFrame) {
            auto octet = ltv.get<CodecSpecificConfigurationLtv::octetsPerCodecFrame>();
            opus_config.octetsPerFrame = octet.value;
        } else if (ltv.getTag() == CodecSpecificConfigurationLtv::codecFrameBlocksPerSDU) {
            auto block = ltv.get<CodecSpecificConfigurationLtv::codecFrameBlocksPerSDU>();
            opus_config.blocksPerSdu = block.value;
        }
    }
    opus_config.channelMode = ChannelMode::STEREO;
    return opus_config;
}

bool isA2dpSwOffloadAvailable() {
    return ::android::base::GetBoolProperty(kEnableA2dpCodecExtensibility, false) &&
           ::android::base::GetBoolProperty(kPropertySwOffload, false);
}

std::optional<AudioConfiguration> convertToOpusAudioConfiguration_Legacy(
        const AudioConfiguration& audio_config_, std::optional<bool>& is_stream_active) {
    if (audio_config_.getTag() == AudioConfiguration::leAudioConfig) {
        is_stream_active = false;
        auto le_audio_config = audio_config_.get<AudioConfiguration::leAudioConfig>();
        // Conversion from extension to Lc3Configuration
        LOG(DEBUG) << __func__
                   << ": leAudioConfig detected, len = " << le_audio_config.streamMap.size();
        for (auto info : le_audio_config.streamMap) {
            LOG(DEBUG) << __func__ << ": info is " << info.toString();
            if (info.streamHandle != 0) {
                is_stream_active = true;
            }
            if (info.aseConfiguration.has_value()) {
                auto ase_config = info.aseConfiguration.value();
                auto codec_id = ase_config.codecId;
                if (codec_id.has_value() && codec_id.value().getTag() == CodecId::vendor) {
                    auto cid = codec_id.value().get<CodecId::vendor>();
                    if (cid == opus_codec && ase_config.vendorCodecConfiguration.has_value()) {
                        OpusConfiguration opus_config = getOpusConfigFromCodecConfig_Legacy(
                                getCodecConfigFromVendorCodecConfiguration(
                                        ase_config.vendorCodecConfiguration.value()));
                        LOG(DEBUG)
                                << __func__
                                << ": converted and set to OPUS config: " << opus_config.toString();
                        if (::android::base::GetBoolProperty(kPropertySwOffload, false) &&
                            opus_config.samplingFrequencyHz == kOpusHiresSamplingFrequency) {
                            LOG(INFO) << __func__
                                      << ": Detect premium audio, use software offload path.";

                            if (info.streamHandle != 0) {
                                swoff::AudioConfig audio_config_sw_off = {
                                        .bitdepth = kOpusHiresBitPerSample,
                                        .sample_rate = kOpusHiresSamplingFrequency,
                                        .frame_duration_us = opus_config.frameDurationUs,
                                        .codec_type = swoff::OPUS,
                                        .codec_config.opus = {opus_config.octetsPerFrame,
                                                              kOpusHiresVbr, kOpusHiresComplexity}};

                                std::vector<swoff::IsoStream> iso_streams = {
                                        {static_cast<uint16_t>(info.streamHandle),
                                         static_cast<uint32_t>(info.audioChannelAllocation)}};

                                auto cbacks = std::make_shared<LeAudioSwOffloadCallbacks>(
                                        swoff::SwoffDirection::INPUT);
                                LeAudioSwOffloadInstance::sw_offload_tx_streams_ =
                                        std::make_shared<swoff::LeAudioStream>(
                                                iso_streams, audio_config_sw_off, cbacks,
                                                swoff::SwoffDirection::INPUT);
                            } else {
                                LOG(WARNING) << __func__
                                             << ": ISO stream handle is 0, do not initialte "
                                                "stream in software offload library.";
                            }

                            PcmConfiguration pcm_config{
                                    .sampleRateHz = kOpusHiresSamplingFrequency,
                                    .channelMode = ChannelMode::STEREO,
                                    .bitsPerSample = kOpusHiresBitPerSample,
                                    .dataIntervalUs = opus_config.frameDurationUs};

                            LeAudioSwOffloadInstance::is_using_tx_swoffload_ = true;
                            return pcm_config;
                        } else {
                            LeAudioConfiguration audio_config;
                            audio_config.leAudioCodecConfig = opus_config;
                            audio_config.codecType = CodecType::OPUS;
                            audio_config.streamMap = le_audio_config.streamMap;
                            audio_config.peerDelayUs = le_audio_config.peerDelayUs;
                            audio_config.vendorSpecificMetadata =
                                    le_audio_config.vendorSpecificMetadata;
                            return audio_config;
                        }
                    }
                }
            }
        }
    }
    return std::nullopt;
}

std::optional<AudioConfiguration> resolveOffloadAudioConfiguration(
        const AudioConfiguration& audio_config_, std::optional<bool>& is_stream_active,
        SessionType session_type) {
    if (!com::android::btaudio::hal::flags::leaudio_bidirectional_sw_offload()) {
        return convertToOpusAudioConfiguration_Legacy(audio_config_, is_stream_active);
    }
    if (audio_config_.getTag() != AudioConfiguration::leAudioConfig) {
        return std::nullopt;
    }

    is_stream_active = false;
    auto le_audio_config = audio_config_.get<AudioConfiguration::leAudioConfig>();
    LOG(DEBUG) << __func__
               << ": leAudioConfig detected, len = " << le_audio_config.streamMap.size();

    std::vector<swoff::IsoStream> swoff_iso_streams;
    int channels_per_stream = 0;
    uint32_t session_channel_allocation = 0;
    bool is_sw_offload_configured = false;

    swoff::CodecType codec_type = swoff::OPUS;
    int sample_rate = 48000;
    int frame_duration_us = 10000;
    int octets_per_frame = 0;

    for (auto info : le_audio_config.streamMap) {
        LOG(DEBUG) << __func__ << ": info is " << info.toString();
        if (info.streamHandle != 0) {
            is_stream_active = true;
        }
        session_channel_allocation |= info.audioChannelAllocation;
        if (!info.aseConfiguration.has_value()) {
            continue;
        }

        auto ase_config = info.aseConfiguration.value();
        auto codec_id = ase_config.codecId;
        if (!codec_id.has_value()) {
            continue;
        }

        if (codec_id.value().getTag() == CodecId::vendor) {
            auto cid = codec_id.value().get<CodecId::vendor>();
            if (cid == opus_codec && ase_config.vendorCodecConfiguration.has_value()) {
                auto ltv_vector = getCodecConfigFromVendorCodecConfiguration(
                        ase_config.vendorCodecConfiguration.value());
                auto parsed_params = parseCodecSpecificConfiguration(ltv_vector);

                OpusConfiguration opus_config;
                opus_config.samplingFrequencyHz = parsed_params.sample_rate;
                opus_config.frameDurationUs = parsed_params.frame_duration_us;
                opus_config.octetsPerFrame = parsed_params.octets_per_frame;
                opus_config.blocksPerSdu = parsed_params.blocks_per_sdu;
                opus_config.pcmBitDepth = 16;
                opus_config.channelMode = ChannelMode::STEREO;
                LOG(DEBUG) << __func__
                           << ": converted and set to OPUS config: " << opus_config.toString();

                if (::android::base::GetBoolProperty(kPropertySwOffload, false) &&
                    opus_config.samplingFrequencyHz == kOpusHiresSamplingFrequency) {
                    LOG(INFO) << __func__ << ": Detect premium audio, use software offload path.";

                    is_sw_offload_configured = true;
                    codec_type = swoff::OPUS;
                    sample_rate = kOpusHiresSamplingFrequency;
                    frame_duration_us = opus_config.frameDurationUs;
                    octets_per_frame = opus_config.octetsPerFrame;

                    if (info.streamHandle != 0) {
                        swoff_iso_streams.push_back(
                                {static_cast<uint16_t>(info.streamHandle),
                                 static_cast<uint32_t>(info.audioChannelAllocation)});
                    } else {
                        LOG(WARNING) << __func__
                                     << ": ISO stream handle is 0, do not initialte "
                                        "stream in software offload library.";
                    }
                } else {
                    LeAudioConfiguration audio_config;
                    audio_config.leAudioCodecConfig = opus_config;
                    audio_config.codecType = CodecType::OPUS;
                    audio_config.streamMap = le_audio_config.streamMap;
                    audio_config.peerDelayUs = le_audio_config.peerDelayUs;
                    audio_config.vendorSpecificMetadata = le_audio_config.vendorSpecificMetadata;
                    return audio_config;
                }
            }
        } else if (codec_id.value().getTag() == CodecId::core) {
            auto cid = codec_id.value().get<CodecId::core>();
            if (cid == CodecId::Core::LC3 &&
                ::android::base::GetBoolProperty(kPropertyLc3SwOffload, false)) {
                LOG(INFO) << __func__ << ": Use software offload path for LC3";

                is_sw_offload_configured = true;
                auto parsed_params = parseCodecSpecificConfiguration(ase_config.codecConfiguration);

                codec_type = swoff::LC3;
                sample_rate = parsed_params.sample_rate;
                frame_duration_us = parsed_params.frame_duration_us;
                octets_per_frame = parsed_params.octets_per_frame;

                int channel_count = std::bitset<32>(info.audioChannelAllocation).count();
                if (channel_count == 0) {
                    channel_count = 1;
                }
                channels_per_stream = std::max(channels_per_stream, channel_count);
                LOG(DEBUG) << __func__ << ": LC3 SWOFF config: sample_rate=" << sample_rate
                           << ", frame_duration_us=" << frame_duration_us
                           << ", octets_per_frame=" << octets_per_frame
                           << ", channel_count=" << channel_count
                           << ", total_octets_per_frame=" << octets_per_frame * channel_count;

                if (info.streamHandle != 0) {
                    swoff_iso_streams.push_back(
                            {static_cast<uint16_t>(info.streamHandle),
                             static_cast<uint32_t>(info.audioChannelAllocation)});
                } else {
                    LOG(WARNING) << __func__
                                 << ": ISO stream handle is 0, do not initialte "
                                    "stream in software offload library.";
                }
            }
        }
    }

    if (is_sw_offload_configured) {
        swoff::AudioConfig final_audio_config_sw_off;
        int8_t bits_per_sample = 16;

        if (codec_type == swoff::OPUS) {
            bits_per_sample = kOpusHiresBitPerSample;
            final_audio_config_sw_off = {
                    .bitdepth = kOpusHiresBitPerSample,
                    .sample_rate = sample_rate,
                    .frame_duration_us = frame_duration_us,
                    .codec_type = swoff::OPUS,
                    .codec_config.opus = {octets_per_frame, kOpusHiresVbr, kOpusHiresComplexity}};
        } else {
            int total_block_bytes = octets_per_frame * channels_per_stream;

            final_audio_config_sw_off = {.bitdepth = 16,
                                         .sample_rate = sample_rate,
                                         .frame_duration_us = frame_duration_us,
                                         .codec_type = swoff::LC3,
                                         .codec_config.lc3 = {false, total_block_bytes}};
        }

        swoff::SwoffDirection dir =
                (session_type == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
                 session_type == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_ENCODING_DATAPATH)
                        ? swoff::SwoffDirection::INPUT
                        : swoff::SwoffDirection::OUTPUT;

        if (!swoff_iso_streams.empty()) {
            auto cbacks = std::make_shared<LeAudioSwOffloadCallbacks>(dir);
            auto new_stream = std::make_shared<swoff::LeAudioStream>(
                    swoff_iso_streams, final_audio_config_sw_off, cbacks, dir);

            if (dir == swoff::SwoffDirection::INPUT) {
                LeAudioSwOffloadInstance::sw_offload_tx_streams_ = new_stream;
            } else {
                LeAudioSwOffloadInstance::sw_offload_rx_streams_ = new_stream;
            }
        }

        if (dir == swoff::SwoffDirection::INPUT) {
            LeAudioSwOffloadInstance::is_using_tx_swoffload_ = true;
        } else {
            LeAudioSwOffloadInstance::is_using_rx_swoffload_ = true;
        }

        ChannelMode channel_mode = ChannelMode::STEREO;
        if (codec_type == swoff::LC3) {
            if (session_channel_allocation == 0) {
                channel_mode = ChannelMode::MONO;
            } else {
                channel_mode = ChannelMode::STEREO;
            }
        }

        PcmConfiguration pcm_config{.sampleRateHz = final_audio_config_sw_off.sample_rate,
                                    .channelMode = channel_mode,
                                    .bitsPerSample = bits_per_sample,
                                    .dataIntervalUs = final_audio_config_sw_off.frame_duration_us};
        LOG(INFO) << __func__ << ": pcm_config: " << pcm_config.toString();
        return pcm_config;
    }

    return std::nullopt;
}

size_t HandleSoftwareOffloadA2dpOutData(const void* buffer, size_t bytes) {
    if (!A2dpSwOffloadInstance::is_using_swoffload_ ||
        !A2dpSwOffloadInstance::is_swoff_stream_running_) {
        return 0;
    }

    size_t total_written = swoff::a2dp::A2dpAudio::write(buffer, bytes);

    if (total_written != bytes) {
        LOG(WARNING) << " Software offload write not complete.";
    }
    return total_written;
}

std::optional<PcmConfiguration> SetSoftwareOffloaderConfiguration(
        const AudioConfiguration& audio_config) {
    PcmConfiguration pcm_config;

    if (audio_config.getTag() == AudioConfiguration::a2dp) {
        auto a2dp_audio_config = audio_config.get<AudioConfiguration::a2dp>();
        swoff::a2dp::AudioConfig sw_config = {};

        if (a2dp_audio_config.codecId == CodecId::A2dp::SBC) {
            SbcParameters sbc_params = {};
            A2dpOffloadCodecSbc::ParseConfiguration(a2dp_audio_config.configuration, &sbc_params);
            pcm_config = {.channelMode = sbc_params.channelMode,
                          .dataIntervalUs = kFrameDurationUs,
                          .sampleRateHz = sbc_params.samplingFrequencyHz,
                          .bitsPerSample = static_cast<int8_t>(sbc_params.bitdepth)};
            sw_config.channel_mode = static_cast<int>(sbc_params.channelMode);
            sw_config.bitdepth = sbc_params.bitdepth;
            sw_config.sample_rate = sbc_params.samplingFrequencyHz;
            sw_config.frame_duration_us = kFrameDurationUs;
            sw_config.codec_type = swoff::a2dp::CodecType::SBC;
            sw_config.codec_config.sbc.allocation_method =
                    sbc_params.allocation_method == SbcParameters::AllocationMethod::SNR
                            ? swoff::a2dp::SbcConfig::AllocationMethod::SNR
                            : swoff::a2dp::SbcConfig::AllocationMethod::LOUDNESS;
            sw_config.codec_config.sbc.block_length = sbc_params.block_length;
            sw_config.codec_config.sbc.max_bitpool = sbc_params.max_bitpool;
            sw_config.codec_config.sbc.min_bitpool = sbc_params.min_bitpool;
            sw_config.codec_config.sbc.subbands = sbc_params.subbands;
        } else {
            LOG(ERROR) << __func__ << ": codec not supported";
            return std::nullopt;
        }

        A2dpSwOffloadInstance::sw_offload_cbacks_ = std::make_shared<A2dpSwOffloadCallbacks>();

        bool status =
                swoff::a2dp::A2dpAudio::setup(sw_config, A2dpSwOffloadInstance::sw_offload_cbacks_);

        A2dpSwOffloadInstance::is_using_swoffload_ = true;
        return std::make_optional<PcmConfiguration>(pcm_config);
    } else {
        LOG(ERROR) << ": TAG not supported";
        return std::nullopt;
    }
}

const AudioConfiguration BluetoothAudioSession::GetAudioConfig() {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        switch (session_type_) {
            case SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH:
            case SessionType::A2DP_HARDWARE_OFFLOAD_DECODING_DATAPATH:
                return AudioConfiguration(CodecConfiguration{});
            case SessionType::HFP_HARDWARE_OFFLOAD_DATAPATH:
                return AudioConfiguration(HfpConfiguration{});
            case SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH:
            case SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH:
            case SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_ENCODING_DATAPATH:
            case SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_DECODING_DATAPATH:
                return AudioConfiguration(LeAudioConfiguration{});
            case SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_ENCODING_DATAPATH:
            case SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_DECODING_DATAPATH:
                return AudioConfiguration(LeAudioBroadcastConfiguration{});
            default:
                return AudioConfiguration(PcmConfiguration{});
        }
    }
    return *audio_config_;
}

void BluetoothAudioSession::ReportAudioConfigChanged(const AudioConfiguration& audio_config) {
    std::vector<std::pair<uint16_t, std::shared_ptr<PortStatusCallbacks>>> observers_copy;
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
        session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
        if (audio_config.getTag() != AudioConfiguration::leAudioConfig) {
            LOG(ERROR) << __func__
                       << " invalid audio config type for SessionType =" << toString(session_type_);
            return;
        }
    } else if (session_type_ ==
                       SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
               session_type_ ==
                       SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
        if (audio_config.getTag() != AudioConfiguration::leAudioBroadcastConfig) {
            LOG(ERROR) << __func__
                       << " invalid audio config type for SessionType =" << toString(session_type_);
            return;
        }
    } else if (session_type_ == SessionType::HFP_HARDWARE_OFFLOAD_DATAPATH) {
        if (audio_config.getTag() != AudioConfiguration::hfpConfig) {
            LOG(ERROR) << __func__
                       << " invalid audio config type for SessionType =" << toString(session_type_);
            return;
        }
    } else if (IsHfpSoftwareSession(session_type_)) {
        if (audio_config.getTag() != AudioConfiguration::pcmConfig) {
            LOG(ERROR) << __func__
                       << " invalid audio config type for SessionType =" << toString(session_type_);
            return;
        }
    } else if (isA2dpSwOffloadAvailable() &&
               session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
        if (audio_config.getTag() != AudioConfiguration::a2dp) {
            LOG(ERROR) << __func__
                       << " invalid audio config type for SessionType =" << toString(session_type_);
            return;
        }
    } else {
        LOG(ERROR) << __func__ << " invalid SessionType =" << toString(session_type_);
        return;
    }

    if (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
        session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
        // reset swoffload when new config is coming with offload session type
        LeAudioSwOffloadInstance::releaseSwOffload(session_type_);
    }

    if (A2dpSwOffloadInstance::is_using_swoffload_ &&
        session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
        A2dpSwOffloadInstance::releaseSwOffload();
    }

    audio_config_ = std::make_unique<AudioConfiguration>(audio_config);

    std::optional<bool> is_stream_active;
    auto opus_audio_config =
            resolveOffloadAudioConfiguration(audio_config, is_stream_active, session_type_);

    if (opus_audio_config.has_value()) {
        audio_config_ = std::make_unique<AudioConfiguration>(opus_audio_config.value());
    } else if (isA2dpSwOffloadAvailable() &&
               session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
        std::optional<PcmConfiguration> pcm_config =
                SetSoftwareOffloaderConfiguration(audio_config);
        if (pcm_config.has_value()) {
            audio_config_ = std::make_unique<AudioConfiguration>(pcm_config.value());
            LOG(DEBUG) << __func__ << " successfully configured Software Offloader";
        } else {
            LOG(WARNING) << __func__ << " failed to setup software Software Offloader";
        }
    }

    if (is_stream_active.has_value() && !is_stream_active.value()) {
        LOG(WARNING) << __func__ << " - SessionType=" << toString(session_type_)
                     << " has NO active stream.";
        return;
    }

    if (observers_.empty()) {
        LOG(WARNING) << __func__ << " - SessionType=" << toString(session_type_)
                     << " has NO port state observer";
        return;
    }

    bool deadlock_guard = com::android::btaudio::hal::flags::audio_session_cb_deadlock_guard();
    if (deadlock_guard) {
        observers_copy.assign(observers_.begin(), observers_.end());
        lock.unlock();
        for (const auto& observer : observers_copy) {
            uint16_t cookie = observer.first;
            std::shared_ptr<struct PortStatusCallbacks> cb = observer.second;
            LOG(INFO) << __func__ << " for SessionType=" << toString(session_type_)
                      << ", bluetooth_audio=0x" << ::android::base::StringPrintf("%04x", cookie);
            if (cb->audio_configuration_changed_cb_ != nullptr) {
                cb->audio_configuration_changed_cb_(cookie);
            }
        }
    } else {
        for (auto& observer : observers_) {
            uint16_t cookie = observer.first;
            std::shared_ptr<struct PortStatusCallbacks> cb = observer.second;
            LOG(INFO) << __func__ << " for SessionType=" << toString(session_type_)
                      << ", bluetooth_audio=0x" << ::android::base::StringPrintf("%04x", cookie);
            if (cb->audio_configuration_changed_cb_ != nullptr) {
                cb->audio_configuration_changed_cb_(cookie);
            }
        }
    }
}

bool BluetoothAudioSession::IsSessionReady(bool is_primary_hal) {
    std::lock_guard<std::recursive_mutex> guard(mutex_);

    bool is_mq_valid =
            (session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
             session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
             session_type_ == SessionType::HFP_HARDWARE_OFFLOAD_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_DECODING_DATAPATH ||
             (data_mq_ != nullptr && data_mq_->isValid()));

    if (::android::base::GetBoolProperty(kPropertySwOffload, false)) {
        if (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
            session_type_ == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_ENCODING_DATAPATH) {
            if (!is_primary_hal) {
                is_mq_valid &= LeAudioSwOffloadInstance::is_using_tx_swoffload_.load();
            }
        } else if (com::android::btaudio::hal::flags::leaudio_bidirectional_sw_offload() &&
                   (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
                    session_type_ == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_DECODING_DATAPATH)) {
            if (!is_primary_hal) {
                is_mq_valid &= LeAudioSwOffloadInstance::is_using_rx_swoffload_.load();
            }
        } else if (session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
            if (!is_primary_hal) {
                LOG(DEBUG) << __func__ << ": is_mq_valid: " << is_mq_valid
                           << ", load(): " << A2dpSwOffloadInstance::is_using_swoffload_.load();
                is_mq_valid &= A2dpSwOffloadInstance::is_using_swoffload_.load();
            }
        }
    }

    return stack_iface_ != nullptr && is_mq_valid && audio_config_ != nullptr;
}

bool BluetoothAudioSession::IsSessionReadyInternal() {
    std::lock_guard<std::recursive_mutex> guard(mutex_);

    bool is_mq_valid =
            (session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
             session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
             session_type_ == SessionType::HFP_HARDWARE_OFFLOAD_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_DECODING_DATAPATH ||
             (data_mq_ != nullptr && data_mq_->isValid()));
    return stack_iface_ != nullptr && is_mq_valid && audio_config_ != nullptr;
}

/***
 *
 * Status callback methods
 *
 ***/

uint16_t BluetoothAudioSession::RegisterStatusCback(const PortStatusCallbacks& callbacks) {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    uint16_t cookie = ObserversCookieGetInitValue(session_type_);
    uint16_t cookie_upper_bound = ObserversCookieGetUpperBound(session_type_);

    while (cookie < cookie_upper_bound) {
        if (observers_.find(cookie) == observers_.end()) {
            break;
        }
        ++cookie;
    }
    if (cookie >= cookie_upper_bound) {
        LOG(ERROR) << __func__ << " - SessionType=" << toString(session_type_) << " has "
                   << observers_.size() << " observers already (No Resource)";
        return kObserversCookieUndefined;
    }
    std::shared_ptr<PortStatusCallbacks> cb = std::make_shared<PortStatusCallbacks>();
    *cb = callbacks;
    observers_[cookie] = cb;
    return cookie;
}

void BluetoothAudioSession::UnregisterStatusCback(uint16_t cookie) {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (observers_.erase(cookie) != 1) {
        LOG(WARNING) << __func__ << " - SessionType=" << toString(session_type_)
                     << " no such provider=0x" << ::android::base::StringPrintf("%04x", cookie);
    }
}

/***
 *
 * Stream methods
 *
 ***/

bool BluetoothAudioSession::StartStream(bool is_low_latency) {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        LOG(DEBUG) << __func__ << " - SessionType=" << toString(session_type_) << " has NO session";
        return false;
    }
    auto hal_retval = stack_iface_->startStream(is_low_latency);
    if (!hal_retval.isOk()) {
        LOG(WARNING) << __func__ << " - IBluetoothAudioPort SessionType=" << toString(session_type_)
                     << " failed";
        return false;
    }
    return true;
}

bool BluetoothAudioSession::SuspendStream() {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        LOG(DEBUG) << __func__ << " - SessionType=" << toString(session_type_) << " has NO session";
        return false;
    }
    auto hal_retval = stack_iface_->suspendStream();
    if (!hal_retval.isOk()) {
        LOG(WARNING) << __func__ << " - IBluetoothAudioPort SessionType=" << toString(session_type_)
                     << " failed";
        return false;
    }
    return true;
}

void BluetoothAudioSession::StopStream() {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        return;
    }
    auto hal_retval = stack_iface_->stopStream();
    if (!hal_retval.isOk()) {
        LOG(WARNING) << __func__ << " - IBluetoothAudioPort SessionType=" << toString(session_type_)
                     << " failed";
    }
}

/***
 *
 * Private methods
 *
 ***/

bool BluetoothAudioSession::UpdateDataPath(const DataMQDesc* mq_desc) {
    if (mq_desc == nullptr) {
        // usecase of reset by nullptr
        data_mq_ = nullptr;
        return true;
    }
    std::unique_ptr<DataMQ> temp_mq;
    temp_mq.reset(new DataMQ(*mq_desc));
    if (!temp_mq || !temp_mq->isValid()) {
        data_mq_ = nullptr;
        return false;
    }
    data_mq_ = std::move(temp_mq);
    return true;
}

bool BluetoothAudioSession::UpdateAudioConfig(const AudioConfiguration& audio_config) {
    bool is_software_session =
            (session_type_ == SessionType::A2DP_SOFTWARE_ENCODING_DATAPATH ||
             session_type_ == SessionType::HEARING_AID_SOFTWARE_ENCODING_DATAPATH ||
             IsHfpSoftwareSession(session_type_) ||
             session_type_ == SessionType::LE_AUDIO_SOFTWARE_DECODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_SOFTWARE_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_BROADCAST_SOFTWARE_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_BROADCAST_SOFTWARE_DECODING_DATAPATH ||
             session_type_ == SessionType::A2DP_SOFTWARE_DECODING_DATAPATH);
    bool is_offload_a2dp_session =
            (session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_DECODING_DATAPATH);
    bool is_offload_hfp_session = session_type_ == SessionType::HFP_HARDWARE_OFFLOAD_DATAPATH;
    bool is_offload_le_audio_unicast_session =
            (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_DECODING_DATAPATH);
    bool is_offload_le_audio_broadcast_session =
            (session_type_ == SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
             session_type_ == SessionType::LE_AUDIO_BROADCAST_HARDWARE_OFFLOAD_DECODING_DATAPATH);
    auto audio_config_tag = audio_config.getTag();
    bool is_software_audio_config =
            (is_software_session && audio_config_tag == AudioConfiguration::pcmConfig);
    bool is_a2dp_offload_audio_config =
            (is_offload_a2dp_session && (audio_config_tag == AudioConfiguration::a2dp ||
                                         audio_config_tag == AudioConfiguration::a2dpConfig));
    bool is_hfp_offload_audio_config =
            (is_offload_hfp_session && audio_config_tag == AudioConfiguration::hfpConfig);
    bool is_le_audio_offload_unicast_audio_config =
            (is_offload_le_audio_unicast_session &&
             audio_config_tag == AudioConfiguration::leAudioConfig);
    bool is_le_audio_offload_broadcast_audio_config =
            (is_offload_le_audio_broadcast_session &&
             audio_config_tag == AudioConfiguration::leAudioBroadcastConfig);
    if (!is_software_audio_config && !is_a2dp_offload_audio_config &&
        !is_hfp_offload_audio_config && !is_le_audio_offload_unicast_audio_config &&
        !is_le_audio_offload_broadcast_audio_config) {
        return false;
    }

    if (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
        session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
        // reset swoffload when new config is coming with offload session
        // type
        LeAudioSwOffloadInstance::releaseSwOffload(session_type_);
    }

    if (A2dpSwOffloadInstance::is_using_swoffload_ &&
        session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
        A2dpSwOffloadInstance::releaseSwOffload();
    }

    audio_config_ = std::make_unique<AudioConfiguration>(audio_config);

    std::optional<bool> is_stream_active;
    auto opus_audio_config =
            resolveOffloadAudioConfiguration(audio_config, is_stream_active, session_type_);
    if (opus_audio_config.has_value()) {
        audio_config_ = std::make_unique<AudioConfiguration>(opus_audio_config.value());
    } else if (isA2dpSwOffloadAvailable() &&
               session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
        /* Prepare PCM config for possible data processing for Software Offloading
         */
        std::optional<PcmConfiguration> pcm_config =
                SetSoftwareOffloaderConfiguration(audio_config);
        if (pcm_config.has_value()) {
            audio_config_ = std::make_unique<AudioConfiguration>(pcm_config.value());
            LOG(DEBUG) << __func__ << " successfully configured Software Offloader";
        } else {
            LOG(WARNING) << __func__ << " failed to setup software Software Offloader";
        }
    }
    return true;
}

void BluetoothAudioSession::ReportSessionStatus() {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (observers_.empty()) {
        LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_)
                  << " has NO port state observer";
        return;
    }
    bool deadlock_guard = com::android::btaudio::hal::flags::audio_session_cb_deadlock_guard();
    if (deadlock_guard) {
        std::vector<std::pair<uint16_t, std::shared_ptr<PortStatusCallbacks>>> observers_copy(
            observers_.begin(), observers_.end());
        lock.unlock();
        for (const auto& observer : observers_copy) {
            uint16_t cookie = observer.first;
            std::shared_ptr<PortStatusCallbacks> callback = observer.second;
            LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_)
                      << " notify to bluetooth_audio=0x"
                      << ::android::base::StringPrintf("%04x", cookie);
            callback->session_changed_cb_(cookie);
        }
    } else {
        for (auto& observer : observers_) {
            uint16_t cookie = observer.first;
            std::shared_ptr<PortStatusCallbacks> callback = observer.second;
            LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_)
                      << " notify to bluetooth_audio=0x"
                      << ::android::base::StringPrintf("%04x", cookie);
            callback->session_changed_cb_(cookie);
        }
    }
}

/***
 *
 * PCM methods
 *
 ***/

size_t BluetoothAudioSession::OutWritePcmData(const void* buffer, size_t bytes) {
    if (buffer == nullptr || bytes <= 0) {
        return 0;
    }

    if (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
        std::unique_lock<std::recursive_mutex> lock(mutex_);
        if (LeAudioSwOffloadInstance::is_using_tx_swoffload_) {
            if (!LeAudioSwOffloadInstance::is_tx_swoff_stream_running_) {
                return 0;
            }
            if (LeAudioSwOffloadInstance::sw_offload_tx_streams_ == nullptr) {
                return 0;
            }
            size_t total_written =
                    LeAudioSwOffloadInstance::sw_offload_tx_streams_->write(buffer, bytes);

            if (total_written != bytes) {
                LOG(WARNING) << "Software offload write not complete.";
            }
            return total_written;
        } else {
            return 0;
        }
    } else if (session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
        std::unique_lock<std::recursive_mutex> lock(mutex_);
        return HandleSoftwareOffloadA2dpOutData(buffer, bytes);
    } else {
        size_t total_written = 0;
        int initial_timeout_ms = fmq_write_timeout_ms_;
        int timeout_ms = initial_timeout_ms;
        int poll_ms = kWritePollMs;
        do {
            std::unique_lock<std::recursive_mutex> lock(mutex_);
            if (!IsSessionReadyInternal()) {
                break;
            }
            size_t num_bytes_to_write = data_mq_->availableToWrite();
            if (num_bytes_to_write) {
                if (num_bytes_to_write > (bytes - total_written)) {
                    num_bytes_to_write = bytes - total_written;
                }

                if (!data_mq_->write(static_cast<const MQDataType*>(buffer) + total_written,
                                     num_bytes_to_write)) {
                    LOG(ERROR) << "FMQ datapath writing " << total_written << "/" << bytes
                               << " failed";
                    return total_written;
                }
                total_written += num_bytes_to_write;
            } else if (timeout_ms >= poll_ms) {
                lock.unlock();
                usleep(poll_ms * 1000);
                timeout_ms -= poll_ms;
            } else {
                LOG(DEBUG) << "Data " << total_written << "/" << bytes << " overflow "
                           << (initial_timeout_ms - timeout_ms) << " ms";
                return total_written;
            }
        } while (total_written < bytes);
        return total_written;
    }
}

size_t BluetoothAudioSession::InReadPcmData(void* buffer, size_t bytes) {
    if (buffer == nullptr || bytes <= 0) {
        return 0;
    }
    if (session_type_ == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH) {
        if (!com::android::btaudio::hal::flags::leaudio_bidirectional_sw_offload()) {
            return 0;
        }
        std::unique_lock<std::recursive_mutex> lock(mutex_);
        if (LeAudioSwOffloadInstance::is_using_rx_swoffload_) {
            if (!LeAudioSwOffloadInstance::is_rx_swoff_stream_running_) {
                return 0;
            }
            if (LeAudioSwOffloadInstance::sw_offload_rx_streams_ == nullptr) {
                return 0;
            }
            size_t total_read =
                    LeAudioSwOffloadInstance::sw_offload_rx_streams_->read(buffer, bytes);

            if (total_read != bytes) {
                LOG(WARNING) << "Software offload read not complete.";
            }
            return total_read;
        } else {
            return 0;
        }
    } else {
        size_t total_read = 0;
        int initial_timeout_ms = fmq_read_timeout_ms_;
        int timeout_ms = initial_timeout_ms;
        int poll_ms = kReadPollMs;
        do {
            std::unique_lock<std::recursive_mutex> lock(mutex_);
            if (!IsSessionReadyInternal()) {
                break;
            }
            size_t num_bytes_to_read = data_mq_->availableToRead();
            if (num_bytes_to_read) {
                if (num_bytes_to_read > (bytes - total_read)) {
                    num_bytes_to_read = bytes - total_read;
                }
                if (!data_mq_->read(static_cast<MQDataType*>(buffer) + total_read,
                                    num_bytes_to_read)) {
                    LOG(ERROR) << "FMQ datapath reading " << total_read << "/" << bytes
                               << " failed";
                    return total_read;
                }
                total_read += num_bytes_to_read;
            } else if (timeout_ms >= poll_ms) {
                lock.unlock();
                usleep(poll_ms * 1000);
                timeout_ms -= poll_ms;
                continue;
            } else {
                LOG(DEBUG) << "Data " << total_read << "/" << bytes << " overflow "
                           << (initial_timeout_ms - timeout_ms) << " ms";
                return total_read;
            }
        } while (total_read < bytes);
        return total_read;
    }
}

/***
 *
 * Other methods
 *
 ***/

void BluetoothAudioSession::ReportControlStatus(bool start_resp, BluetoothAudioStatus status) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (observers_.empty()) {
        LOG(WARNING) << __func__ << " - SessionType=" << toString(session_type_)
                     << " has NO port state observer";
        return;
    }
    bool deadlock_guard = com::android::btaudio::hal::flags::audio_session_cb_deadlock_guard();
    if (deadlock_guard) {
        std::vector<std::pair<uint16_t, std::shared_ptr<PortStatusCallbacks>>> observers_copy(
            observers_.begin(), observers_.end());
        lock.unlock();
        for (const auto& observer : observers_copy) {
            uint16_t cookie = observer.first;
            std::shared_ptr<PortStatusCallbacks> callback = observer.second;
            LOG(INFO) << __func__ << " - status=" << toString(status)
                      << " for SessionType=" << toString(session_type_) << ", bluetooth_audio=0x"
                      << ::android::base::StringPrintf("%04x", cookie)
                      << (start_resp ? " started" : " suspended");
            callback->control_result_cb_(cookie, start_resp, status);
        }
    } else {
        for (auto& observer : observers_) {
            uint16_t cookie = observer.first;
            std::shared_ptr<PortStatusCallbacks> callback = observer.second;
            LOG(INFO) << __func__ << " - status=" << toString(status)
                      << " for SessionType=" << toString(session_type_) << ", bluetooth_audio=0x"
                      << ::android::base::StringPrintf("%04x", cookie)
                      << (start_resp ? " started" : " suspended");
            callback->control_result_cb_(cookie, start_resp, status);
        }
    }
}

void BluetoothAudioSession::ReportLowLatencyModeAllowedChanged(bool allowed) {
    if (session_type_ != SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH) {
        return;
    }
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    low_latency_allowed_ = allowed;
    // TODO(b/294498919): Remove this after there is API to update latency mode
    // after audio session started. If low_latency_allowed_ is true, the session
    // can support LOW_LATENCY and FREE LatencyMode.
    if (low_latency_allowed_) {
        if (std::find(latency_modes_.begin(), latency_modes_.end(), LatencyMode::LOW_LATENCY) ==
            latency_modes_.end()) {
            LOG(INFO) << __func__ << " - insert LOW_LATENCY LatencyMode";
            latency_modes_.push_back(LatencyMode::LOW_LATENCY);
        }
    }
    if (observers_.empty()) {
        LOG(WARNING) << __func__ << " - SessionType=" << toString(session_type_)
                     << " has NO port state observer";
        return;
    }
    bool deadlock_guard = com::android::btaudio::hal::flags::audio_session_cb_deadlock_guard();
    if (deadlock_guard) {
        std::vector<std::pair<uint16_t, std::shared_ptr<PortStatusCallbacks>>> observers_copy(
            observers_.begin(), observers_.end());
        lock.unlock();
        for (const auto& observer : observers_copy) {
            uint16_t cookie = observer.first;
            std::shared_ptr<PortStatusCallbacks> callback = observer.second;
            LOG(INFO) << __func__ << " - allowed=" << (allowed ? " allowed" : " disallowed");
            if (callback->low_latency_mode_allowed_cb_ != nullptr) {
                callback->low_latency_mode_allowed_cb_(cookie, allowed);
            }
        }
    } else {
        for (auto& observer : observers_) {
            uint16_t cookie = observer.first;
            std::shared_ptr<PortStatusCallbacks> callback = observer.second;
            LOG(INFO) << __func__ << " - allowed=" << (allowed ? " allowed" : " disallowed");
            if (callback->low_latency_mode_allowed_cb_ != nullptr) {
                callback->low_latency_mode_allowed_cb_(cookie, allowed);
            }
        }
    }
}

bool BluetoothAudioSession::GetPresentationPosition(PresentationPosition& presentation_position) {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        LOG(DEBUG) << __func__ << " - SessionType=" << toString(session_type_) << " has NO session";
        return false;
    }
    if (!stack_iface_->getPresentationPosition(&presentation_position).isOk()) {
        LOG(WARNING) << __func__ << " - IBluetoothAudioPort SessionType=" << toString(session_type_)
                     << " failed";
        return false;
    }
    return true;
}

void BluetoothAudioSession::UpdateSourceMetadata(const struct source_metadata& source_metadata) {
    ssize_t track_count = source_metadata.track_count;
    LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_) << "," << track_count
              << " track(s)";
    SourceMetadata hal_source_metadata;
    hal_source_metadata.tracks.resize(track_count);
    for (int i = 0; i < track_count; i++) {
        hal_source_metadata.tracks[i].usage =
                static_cast<media::audio::common::AudioUsage>(source_metadata.tracks[i].usage);
        hal_source_metadata.tracks[i].contentType =
                static_cast<media::audio::common::AudioContentType>(
                        source_metadata.tracks[i].content_type);
        hal_source_metadata.tracks[i].gain = source_metadata.tracks[i].gain;
        LOG(VERBOSE) << __func__ << " - SessionType=" << toString(session_type_)
                     << ", usage=" << toString(hal_source_metadata.tracks[i].usage)
                     << ", content=" << toString(hal_source_metadata.tracks[i].contentType)
                     << ", gain=" << hal_source_metadata.tracks[i].gain;
    }
    UpdateSourceMetadata(hal_source_metadata);
}

void BluetoothAudioSession::UpdateSinkMetadata(const struct sink_metadata& sink_metadata) {
    ssize_t track_count = sink_metadata.track_count;
    LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_) << "," << track_count
              << " track(s)";
    SinkMetadata hal_sink_metadata;
    hal_sink_metadata.tracks.resize(track_count);
    for (int i = 0; i < track_count; i++) {
        hal_sink_metadata.tracks[i].source =
                static_cast<media::audio::common::AudioSource>(sink_metadata.tracks[i].source);
        hal_sink_metadata.tracks[i].gain = sink_metadata.tracks[i].gain;
        LOG(INFO) << __func__ << " - SessionType=" << toString(session_type_)
                  << ", source=" << sink_metadata.tracks[i].source
                  << ", dest_device=" << sink_metadata.tracks[i].dest_device
                  << ", gain=" << sink_metadata.tracks[i].gain
                  << ", dest_device_address=" << sink_metadata.tracks[i].dest_device_address;
    }
    UpdateSinkMetadata(hal_sink_metadata);
}

bool BluetoothAudioSession::UpdateSourceMetadata(const SourceMetadata& hal_source_metadata) {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        LOG(DEBUG) << __func__ << " - SessionType=" << toString(session_type_) << " has NO session";
        return false;
    }

    if (session_type_ == SessionType::A2DP_SOFTWARE_ENCODING_DATAPATH ||
        session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
        session_type_ == SessionType::A2DP_SOFTWARE_DECODING_DATAPATH ||
        session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
        IsHfpSoftwareSession(session_type_)) {
        return false;
    }

    auto hal_retval = stack_iface_->updateSourceMetadata(hal_source_metadata);
    if (!hal_retval.isOk()) {
        LOG(WARNING) << __func__ << " - IBluetoothAudioPort SessionType=" << toString(session_type_)
                     << " failed";
        return false;
    }
    return true;
}

bool BluetoothAudioSession::UpdateSinkMetadata(const SinkMetadata& hal_sink_metadata) {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        LOG(DEBUG) << __func__ << " - SessionType=" << toString(session_type_) << " has NO session";
        return false;
    }

    if (session_type_ == SessionType::A2DP_SOFTWARE_ENCODING_DATAPATH ||
        session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
        session_type_ == SessionType::A2DP_SOFTWARE_DECODING_DATAPATH ||
        session_type_ == SessionType::A2DP_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
        IsHfpSoftwareSession(session_type_)) {
        return false;
    }

    auto hal_retval = stack_iface_->updateSinkMetadata(hal_sink_metadata);
    if (!hal_retval.isOk()) {
        LOG(WARNING) << __func__ << " - IBluetoothAudioPort SessionType=" << toString(session_type_)
                     << " failed";
        return false;
    }
    return true;
}

std::vector<LatencyMode> BluetoothAudioSession::GetSupportedLatencyModes() {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        LOG(DEBUG) << __func__ << " - SessionType=" << toString(session_type_) << " has NO session";
        return std::vector<LatencyMode>();
    }

    std::vector<LatencyMode> supported_latency_modes;
    for (LatencyMode mode : latency_modes_) {
        if (!low_latency_allowed_ && mode == LatencyMode::LOW_LATENCY) {
            // ignore LOW_LATENCY mode if Bluetooth stack doesn't allow
            continue;
        }

        if (session_type_ != SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH &&
            (mode == LatencyMode::DYNAMIC_SPATIAL_AUDIO_SOFTWARE ||
             mode == LatencyMode::DYNAMIC_SPATIAL_AUDIO_HARDWARE)) {
            // DSA_SW and DSA_HW only supported for LE_HARDWARE_OFFLOAD_ENC
            // sessions
            continue;
        }

        supported_latency_modes.push_back(mode);
    }
    LOG(DEBUG) << __func__ << " - Supported LatencyMode=" << toString(supported_latency_modes);
    return supported_latency_modes;
}

void BluetoothAudioSession::SetLatencyMode(const LatencyMode& latency_mode) {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        LOG(DEBUG) << __func__ << " - SessionType=" << toString(session_type_) << " has NO session";
        return;
    }

    auto hal_retval = stack_iface_->setLatencyMode(latency_mode);
    if (!hal_retval.isOk()) {
        LOG(WARNING) << __func__ << " - IBluetoothAudioPort SessionType=" << toString(session_type_)
                     << " failed";
    }
}

void BluetoothAudioSession::UpdateSinkLatency(int64_t latency_ms) {
    std::lock_guard<std::recursive_mutex> guard(mutex_);
    if (!IsSessionReadyInternal()) {
        LOG(DEBUG) << __func__ << " - SessionType=" << toString(session_type_) << " has NO session";
        return;
    }
    auto hal_retval = stack_iface_->updateSinkLatency(latency_ms);
    if (!hal_retval.isOk()) {
        LOG(WARNING) << __func__ << " - IBluetoothAudioPort SessionType=" << toString(session_type_)
                     << " failed";
    }
}

bool BluetoothAudioSession::IsAidlAvailable() {
    if (is_aidl_checked) return is_aidl_available;
    is_aidl_available = (AServiceManager_checkService(
                                 kDefaultAudioProviderFactoryInterface.c_str()) != nullptr);
    is_aidl_checked = true;
    return is_aidl_available;
}

/***
 *
 * BluetoothAudioSessionInstance
 *
 ***/
std::mutex BluetoothAudioSessionInstance::mutex_;
std::unordered_map<SessionType, std::shared_ptr<BluetoothAudioSession>>
        BluetoothAudioSessionInstance::sessions_map_;

std::shared_ptr<BluetoothAudioSession> BluetoothAudioSessionInstance::GetSessionInstance(
        const SessionType& session_type) {
    std::lock_guard<std::mutex> guard(mutex_);

    if (!sessions_map_.empty()) {
        auto entry = sessions_map_.find(session_type);
        if (entry != sessions_map_.end()) {
            return entry->second;
        }
    }
    std::shared_ptr<BluetoothAudioSession> session_ptr =
            std::make_shared<BluetoothAudioSession>(session_type);
    sessions_map_[session_type] = session_ptr;
    return session_ptr;
}

/***
 *
 * LeAudioSwOffload
 *
 ***/
std::shared_ptr<swoff::LeAudioStream> LeAudioSwOffloadInstance::sw_offload_tx_streams_;
std::shared_ptr<swoff::LeAudioStream> LeAudioSwOffloadInstance::sw_offload_rx_streams_;
std::atomic<bool> LeAudioSwOffloadInstance::is_using_tx_swoffload_ = false;
std::atomic<bool> LeAudioSwOffloadInstance::is_using_rx_swoffload_ = false;
std::atomic<bool> LeAudioSwOffloadInstance::is_tx_swoff_stream_running_ = false;
std::atomic<bool> LeAudioSwOffloadInstance::is_rx_swoff_stream_running_ = false;

void LeAudioSwOffloadInstance::releaseSwOffload(SessionType session_type) {
    if (::android::base::GetBoolProperty(kPropertySwOffload, false)) {
        if (session_type == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_ENCODING_DATAPATH ||
            session_type == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_ENCODING_DATAPATH) {
            if (LeAudioSwOffloadInstance::sw_offload_tx_streams_) {
                LeAudioSwOffloadInstance::is_using_tx_swoffload_ = false;
                LeAudioSwOffloadInstance::is_tx_swoff_stream_running_ = false;
                LeAudioSwOffloadInstance::sw_offload_tx_streams_ = nullptr;
            }
        } else if (com::android::btaudio::hal::flags::leaudio_bidirectional_sw_offload() &&
                   (session_type == SessionType::LE_AUDIO_HARDWARE_OFFLOAD_DECODING_DATAPATH ||
                    session_type == SessionType::LE_AUDIO_PERIPHERAL_OFFLOAD_DECODING_DATAPATH)) {
            if (LeAudioSwOffloadInstance::sw_offload_rx_streams_) {
                LeAudioSwOffloadInstance::is_using_rx_swoffload_ = false;
                LeAudioSwOffloadInstance::is_rx_swoff_stream_running_ = false;
                LeAudioSwOffloadInstance::sw_offload_rx_streams_ = nullptr;
            }
        }
    }
}

LeAudioSwOffloadCallbacks::LeAudioSwOffloadCallbacks(swoff::SwoffDirection direction)
    : direction_(direction) {}

void LeAudioSwOffloadCallbacks::start() {
    LOG(INFO) << __func__ << ": Stream started";
    if (direction_ == swoff::SwoffDirection::INPUT) {
        LeAudioSwOffloadInstance::is_tx_swoff_stream_running_ = true;
    } else {
        LeAudioSwOffloadInstance::is_rx_swoff_stream_running_ = true;
    }
}
void LeAudioSwOffloadCallbacks::stop() {
    LOG(INFO) << __func__ << ": Stream stopped";
    if (direction_ == swoff::SwoffDirection::INPUT) {
        LeAudioSwOffloadInstance::is_tx_swoff_stream_running_ = false;
    } else {
        LeAudioSwOffloadInstance::is_rx_swoff_stream_running_ = false;
    }
}

/***
 *
 * A2dpSwOffload
 *
 ***/
std::shared_ptr<A2dpSwOffloadCallbacks> A2dpSwOffloadInstance::sw_offload_cbacks_;
std::atomic<bool> A2dpSwOffloadInstance::is_swoff_stream_running_ = false;
std::atomic<bool> A2dpSwOffloadInstance::is_using_swoffload_ = false;

void A2dpSwOffloadInstance::releaseSwOffload() {
    if (isA2dpSwOffloadAvailable()) {
        swoff::a2dp::A2dpAudio::teardown();
        A2dpSwOffloadInstance::is_using_swoffload_ = false;
        A2dpSwOffloadInstance::is_swoff_stream_running_ = false;
        A2dpSwOffloadInstance::sw_offload_cbacks_ = nullptr;
    }
}

A2dpSwOffloadCallbacks::A2dpSwOffloadCallbacks() = default;

void A2dpSwOffloadCallbacks::on_start() {
    LOG(INFO) << __func__ << ": Stream started";
    A2dpSwOffloadInstance::is_swoff_stream_running_ = true;
}
void A2dpSwOffloadCallbacks::on_stop() {
    LOG(INFO) << __func__ << ": Stream stopped";
    A2dpSwOffloadInstance::is_swoff_stream_running_ = false;
}

}  // namespace audio
}  // namespace bluetooth
}  // namespace hardware
}  // namespace android
}  // namespace aidl
