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

#include <gtest/gtest.h>

#include <optional>
#include <vector>

#include "BluetoothAudioCodecs.h"
#include "aidl/android/hardware/bluetooth/audio/CodecSpecificConfigurationLtv.h"

using aidl::android::hardware::bluetooth::audio::BluetoothAudioCodecs;
using aidl::android::hardware::bluetooth::audio::CodecSpecificConfigurationLtv;

// Helper to create a SamplingFrequency LTV
CodecSpecificConfigurationLtv makeFreqLtv(CodecSpecificConfigurationLtv::SamplingFrequency freq) {
    CodecSpecificConfigurationLtv ltv;
    ltv.set<CodecSpecificConfigurationLtv::Tag::samplingFrequency>(freq);
    return ltv;
}

// Helper to create an AudioChannelAllocation LTV
CodecSpecificConfigurationLtv makeChannelLtv(int32_t bitmask) {
    CodecSpecificConfigurationLtv ltv;
    CodecSpecificConfigurationLtv::AudioChannelAllocation allocation;
    allocation.bitmask = bitmask;
    ltv.set<CodecSpecificConfigurationLtv::Tag::audioChannelAllocation>(allocation);
    return ltv;
}

// Helper to create an OctetsPerCodecFrame LTV
CodecSpecificConfigurationLtv makeOctetsLtv(int32_t value) {
    CodecSpecificConfigurationLtv ltv;
    CodecSpecificConfigurationLtv::OctetsPerCodecFrame octets;
    octets.value = value;
    ltv.set<CodecSpecificConfigurationLtv::Tag::octetsPerCodecFrame>(octets);
    return ltv;
}

TEST(BluetoothAudioCodecsTest, ValidateGoogleOpusCapabilities_Valid) {
    // Valid vendor capabilities payload (Sampling Frequency 48kHz, 2 channels, Octets 20-40)
    std::vector<uint8_t> rawCaps = {
            0x03, 0x01, 0x80, 0x00, // Freq: HZ48000 (bitmask 0x0080)
            0x02, 0x03, 0x03,       // Channel: 1, 2 (bitmask 0x03)
            0x05, 0x04, 0x14, 0x00, 0x28, 0x00 // Octets: min 20, max 40
    };
    std::optional<std::vector<uint8_t>> vendorCaps = rawCaps;

    // Requested configuration (48kHz, 2 channels, 30 octets)
    std::vector<CodecSpecificConfigurationLtv> codecCfg = {
            makeFreqLtv(CodecSpecificConfigurationLtv::SamplingFrequency::HZ48000),
            makeChannelLtv(0x03), // 2 channels
            makeOctetsLtv(30)
    };

    ASSERT_TRUE(BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(codecCfg, vendorCaps));
}

TEST(BluetoothAudioCodecsTest, ValidateGoogleOpusCapabilities_MissingCaps) {
    std::optional<std::vector<uint8_t>> vendorCaps = std::nullopt;
    std::vector<CodecSpecificConfigurationLtv> codecCfg = {
            makeFreqLtv(CodecSpecificConfigurationLtv::SamplingFrequency::HZ48000)
    };

    ASSERT_FALSE(BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(codecCfg, vendorCaps));
}

TEST(BluetoothAudioCodecsTest, ValidateGoogleOpusCapabilities_InvalidFreq) {
    // Capability only supports 16kHz
    std::vector<uint8_t> rawCaps = {
            0x03, 0x01, 0x04, 0x00 // Freq: HZ16000 (bitmask 0x0004)
    };
    std::optional<std::vector<uint8_t>> vendorCaps = rawCaps;

    // Requested 48kHz
    std::vector<CodecSpecificConfigurationLtv> codecCfg = {
            makeFreqLtv(CodecSpecificConfigurationLtv::SamplingFrequency::HZ48000)
    };

    ASSERT_FALSE(BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(codecCfg, vendorCaps));
}

TEST(BluetoothAudioCodecsTest, ValidateGoogleOpusCapabilities_InvalidChannelCount) {
    // Capability only supports 1 channel
    std::vector<uint8_t> rawCaps = {
            0x02, 0x03, 0x01 // Channel: 1 (bitmask 0x01)
    };
    std::optional<std::vector<uint8_t>> vendorCaps = rawCaps;

    // Requested 2 channels (bitmask 0x03)
    std::vector<CodecSpecificConfigurationLtv> codecCfg = {
            makeChannelLtv(0x03)
    };
    ASSERT_FALSE(BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(codecCfg, vendorCaps));

    // Requested 0 channels (bitmask 0x00) - Should be rejected as invalid
    codecCfg = {makeChannelLtv(0x00)};
    ASSERT_FALSE(BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(codecCfg, vendorCaps));

    // Requested 9 channels (bitmask 0x01FF) - Should be rejected as unsupported (> 8)
    codecCfg = {makeChannelLtv(0x01FF)};
    ASSERT_FALSE(BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(codecCfg, vendorCaps));
}

TEST(BluetoothAudioCodecsTest, ValidateGoogleOpusCapabilities_InvalidOctetsRange) {
    // Capability supports octets 20-40
    std::vector<uint8_t> rawCaps = {
            0x05, 0x04, 0x14, 0x00, 0x28, 0x00 // Octets: min 20, max 40
    };
    std::optional<std::vector<uint8_t>> vendorCaps = rawCaps;

    // Requested 50 octets
    std::vector<CodecSpecificConfigurationLtv> codecCfg = {
            makeOctetsLtv(50)
    };

    ASSERT_FALSE(BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(codecCfg, vendorCaps));

    // Requested 10 octets
    codecCfg = { makeOctetsLtv(10) };
    ASSERT_FALSE(BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(codecCfg, vendorCaps));
}

TEST(BluetoothAudioCodecsTest, ValidateGoogleOpusCapabilities_MalformedLtv) {
    // Malformed LTV (length mismatch)
    std::vector<uint8_t> rawCaps = {
            0x05, 0x01, 0x10 // Length 5 but only 3 bytes provided
    };
    std::optional<std::vector<uint8_t>> vendorCaps = rawCaps;

    std::vector<CodecSpecificConfigurationLtv> codecCfg = {
            makeFreqLtv(CodecSpecificConfigurationLtv::SamplingFrequency::HZ48000)
    };

    ASSERT_FALSE(BluetoothAudioCodecs::ValidateGoogleOpusCapabilities(codecCfg, vendorCaps));
}
