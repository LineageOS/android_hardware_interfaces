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

#define LOG_TAG "VtsHalDownmixTargetTest"
#include <android-base/logging.h>

#include <audio_utils/ChannelMix.h>
#include "EffectHelper.h"

using namespace android;

using aidl::android::hardware::audio::common::getChannelCount;
using aidl::android::hardware::audio::effect::Descriptor;
using aidl::android::hardware::audio::effect::Downmix;
using aidl::android::hardware::audio::effect::getEffectTypeUuidDownmix;
using aidl::android::hardware::audio::effect::IEffect;
using aidl::android::hardware::audio::effect::IFactory;
using aidl::android::hardware::audio::effect::Parameter;
using android::audio_utils::channels::ChannelMix;
using android::hardware::audio::common::testing::detail::TestExecutionTracer;

// minimal HAL interface version to run downmix data path test
constexpr int32_t kMinDataTestHalVersion = 2;
// minimal HAL interface version to run ACN mask test
constexpr int32_t kMinAcnTestHalVersion = 5;

// Testing for enum values
static const std::vector<Downmix::Type> kTypeValues = {ndk::enum_range<Downmix::Type>().begin(),
                                                       ndk::enum_range<Downmix::Type>().end()};

// Helper to convert layout mask to AudioChannelLayout
static inline AudioChannelLayout makeLayout(int32_t layout) {
    return AudioChannelLayout::make<AudioChannelLayout::layoutMask>(layout);
}

// Testing for supported layouts from AudioChannelLayout.h
static const std::vector<AudioChannelLayout> kLayoutValues = {
        makeLayout(AudioChannelLayout::LAYOUT_STEREO),
        makeLayout(AudioChannelLayout::LAYOUT_2POINT1),
        makeLayout(AudioChannelLayout::LAYOUT_TRI),
        makeLayout(AudioChannelLayout::LAYOUT_TRI_BACK),
        makeLayout(AudioChannelLayout::LAYOUT_3POINT1),
        makeLayout(AudioChannelLayout::LAYOUT_2POINT0POINT2),
        makeLayout(AudioChannelLayout::LAYOUT_2POINT1POINT2),
        makeLayout(AudioChannelLayout::LAYOUT_3POINT0POINT2),
        makeLayout(AudioChannelLayout::LAYOUT_3POINT1POINT2),
        makeLayout(AudioChannelLayout::LAYOUT_QUAD),
        makeLayout(AudioChannelLayout::LAYOUT_QUAD_SIDE),
        makeLayout(AudioChannelLayout::LAYOUT_SURROUND),
        makeLayout(AudioChannelLayout::LAYOUT_PENTA),
        makeLayout(AudioChannelLayout::LAYOUT_5POINT1),
        makeLayout(AudioChannelLayout::LAYOUT_5POINT1_SIDE),
        makeLayout(AudioChannelLayout::LAYOUT_5POINT1POINT2),
        makeLayout(AudioChannelLayout::LAYOUT_5POINT1POINT4),
        makeLayout(AudioChannelLayout::LAYOUT_6POINT1),
        makeLayout(AudioChannelLayout::LAYOUT_7POINT1),
        makeLayout(AudioChannelLayout::LAYOUT_7POINT1POINT2),
        makeLayout(AudioChannelLayout::LAYOUT_7POINT1POINT4),
        makeLayout(AudioChannelLayout::LAYOUT_9POINT1POINT4),
        makeLayout(AudioChannelLayout::LAYOUT_9POINT1POINT6),
        makeLayout(AudioChannelLayout::LAYOUT_13POINT0),
        makeLayout(AudioChannelLayout::LAYOUT_22POINT2)};

// Testing for supported Ambisonics layouts
static const std::vector<AudioChannelLayout> kAcnLayoutValues = {
        aidl::android::hardware::audio::common::makeAcnAudioChannelLayout(
                AudioChannelLayout::Ambisonics::SourceLayout::FULL_SPHERE, 4),  // Order 1 Full
        aidl::android::hardware::audio::common::makeAcnAudioChannelLayout(
                AudioChannelLayout::Ambisonics::SourceLayout::HORIZONTAL, 3),  // Order 1 Hrz
        aidl::android::hardware::audio::common::makeAcnAudioChannelLayout(
                AudioChannelLayout::Ambisonics::SourceLayout::FULL_SPHERE, 9),  // Order 2 Full
        aidl::android::hardware::audio::common::makeAcnAudioChannelLayout(
                AudioChannelLayout::Ambisonics::SourceLayout::HORIZONTAL, 5),  // Order 2 Hrz
};

static const std::vector<int32_t> kChannels = {
        AudioChannelLayout::CHANNEL_FRONT_LEFT,
        AudioChannelLayout::CHANNEL_FRONT_RIGHT,
        AudioChannelLayout::CHANNEL_FRONT_CENTER,
        AudioChannelLayout::CHANNEL_LOW_FREQUENCY,
        AudioChannelLayout::CHANNEL_BACK_LEFT,
        AudioChannelLayout::CHANNEL_BACK_RIGHT,
        AudioChannelLayout::CHANNEL_BACK_CENTER,
        AudioChannelLayout::CHANNEL_SIDE_LEFT,
        AudioChannelLayout::CHANNEL_SIDE_RIGHT,
        AudioChannelLayout::CHANNEL_FRONT_LEFT_OF_CENTER,
        AudioChannelLayout::CHANNEL_FRONT_RIGHT_OF_CENTER,
        AudioChannelLayout::CHANNEL_TOP_CENTER,
        AudioChannelLayout::CHANNEL_TOP_FRONT_LEFT,
        AudioChannelLayout::CHANNEL_TOP_FRONT_CENTER,
        AudioChannelLayout::CHANNEL_TOP_FRONT_RIGHT,
        AudioChannelLayout::CHANNEL_TOP_BACK_LEFT,
        AudioChannelLayout::CHANNEL_TOP_BACK_CENTER,
        AudioChannelLayout::CHANNEL_TOP_BACK_RIGHT,
        AudioChannelLayout::CHANNEL_TOP_SIDE_LEFT,
        AudioChannelLayout::CHANNEL_TOP_SIDE_RIGHT,
        AudioChannelLayout::CHANNEL_BOTTOM_FRONT_LEFT,
        AudioChannelLayout::CHANNEL_BOTTOM_FRONT_CENTER,
        AudioChannelLayout::CHANNEL_BOTTOM_FRONT_RIGHT,
        AudioChannelLayout::CHANNEL_LOW_FREQUENCY_2,
        AudioChannelLayout::CHANNEL_FRONT_WIDE_LEFT,
        AudioChannelLayout::CHANNEL_FRONT_WIDE_RIGHT,
};

class DownmixEffectHelper : public EffectHelper {
  public:
    void SetUpDownmix(
            AudioChannelLayout inputChannelLayout =
                    AudioChannelLayout::make<AudioChannelLayout::layoutMask>(kDefaultChannelLayout),
            AudioChannelLayout outputChannelLayout =
                    AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                            AudioChannelLayout::LAYOUT_STEREO),
            binder_exception_t expectedException = EX_NONE) {
        ASSERT_NE(nullptr, mFactory);
        ASSERT_NO_FATAL_FAILURE(create(mFactory, mEffect, mDescriptor));

        Parameter::Specific specific = getDefaultParamSpecific();
        Parameter::Common common = EffectHelper::createParamCommon(
                0 /* session */, 1 /* ioHandle */, 44100 /* iSampleRate */, 44100 /* oSampleRate */,
                kFrameCount /* iFrameCount */, kFrameCount /* oFrameCount */, inputChannelLayout,
                outputChannelLayout);
        ASSERT_NO_FATAL_FAILURE(
                open(mEffect, common, specific, &mOpenEffectReturn, expectedException));
        if (expectedException == EX_NONE) {
            ASSERT_NE(nullptr, mEffect);
        }
    }

    void TearDownDownmix() {
        if (mEffect) {
            ASSERT_NO_FATAL_FAILURE(close(mEffect));
            ASSERT_NO_FATAL_FAILURE(destroy(mFactory, mEffect));
            mEffect = nullptr;
            mOpenEffectReturn = IEffect::OpenEffectReturn{};
        }
    }

    Parameter createDownmixParam(Downmix::Type type) {
        return Parameter::make<Parameter::specific>(
                Parameter::Specific::make<Parameter::Specific::downmix>(
                        Downmix::make<Downmix::type>(type)));
    }
    void setParameters(Downmix::Type type) {
        // set parameter
        auto param = createDownmixParam(type);
        EXPECT_STATUS(EX_NONE, mEffect->setParameter(param)) << param.toString();
    }

    void validateParameters(Downmix::Type type) {
        auto leId = Downmix::Id::make<Downmix::Id::commonTag>(Downmix::Tag(Downmix::type));
        auto id = Parameter::Id::make<Parameter::Id::downmixTag>(leId);
        // get parameter
        Parameter getParam;
        EXPECT_STATUS(EX_NONE, mEffect->getParameter(id, &getParam));
        auto expectedParam = createDownmixParam(type);
        EXPECT_EQ(expectedParam, getParam) << "\nexpectedParam:" << expectedParam.toString()
                                           << "\ngetParam:" << getParam.toString();
    }

    Parameter::Specific getDefaultParamSpecific() {
        Downmix dm = Downmix::make<Downmix::type>(Downmix::Type::STRIP);
        Parameter::Specific specific = Parameter::Specific::make<Parameter::Specific::downmix>(dm);
        return specific;
    }

    void setDataTestParams(AudioChannelLayout inputLayout, AudioChannelLayout outputLayout) {
        mInputChannelCount = getChannelCount(inputLayout);
        mInputBufferSize = kFrameCount * mInputChannelCount;
        mInputBuffer.resize(mInputBufferSize);

        mOutputChannelCount = getChannelCount(outputLayout);
        mOutputBufferSize = kFrameCount * mOutputChannelCount;
        mOutputBuffer.resize(mOutputBufferSize);
    }

    bool isLayoutValid(AudioChannelLayout inputLayout) {
        if (inputLayout.getTag() == AudioChannelLayout::layoutMask) {
            int32_t mask = inputLayout.get<AudioChannelLayout::layoutMask>();
            if (mask & kMaxChannelMask) {
                return false;
            }
        }
        return true;
    }

    static const long kFrameCount = 256;
    static constexpr float kMaxDownmixSample = 1;
    // Mask for layouts greater than MAX_INPUT_CHANNELS_SUPPORTED
    static constexpr int32_t kMaxChannelMask =
            ~((1 << ChannelMix<AUDIO_CHANNEL_OUT_STEREO>::MAX_INPUT_CHANNELS_SUPPORTED) - 1);
    std::shared_ptr<IFactory> mFactory;
    Descriptor mDescriptor;
    std::shared_ptr<IEffect> mEffect;
    IEffect::OpenEffectReturn mOpenEffectReturn;

    std::vector<float> mInputBuffer;
    std::vector<float> mOutputBuffer;
    size_t mInputChannelCount;
    size_t mOutputBufferSize;
    size_t mInputBufferSize;
    size_t mOutputChannelCount = 2;
};

/**
 * Here we focus on specific parameter checking, general IEffect interfaces testing performed in
 * VtsAudioEffectTargetTest.
 */
enum ParamName { PARAM_INSTANCE_NAME, PARAM_TYPE };

using DownmixParamTestParam =
        std::tuple<std::pair<std::shared_ptr<IFactory>, Descriptor>, Downmix::Type>;

class DownmixParamTest : public ::testing::TestWithParam<DownmixParamTestParam>,
                         public DownmixEffectHelper {
  public:
    DownmixParamTest() : mParamType(std::get<PARAM_TYPE>(GetParam())) {
        std::tie(mFactory, mDescriptor) = std::get<PARAM_INSTANCE_NAME>(GetParam());
    }

    void SetUp() override { ASSERT_NO_FATAL_FAILURE(SetUpDownmix()); }

    void TearDown() override { TearDownDownmix(); }

    const Downmix::Type mParamType;
};

TEST_P(DownmixParamTest, SetAndGetType) {
    ASSERT_NO_FATAL_FAILURE(setParameters(mParamType));
    ASSERT_NO_FATAL_FAILURE(validateParameters(mParamType));
}

enum FoldParamName { FOLD_INSTANCE_NAME, FOLD_INPUT_LAYOUT, FOLD_TEST_CHANNEL };

using DownmixDataTestParamFold =
        std::tuple<std::pair<std::shared_ptr<IFactory>, Descriptor>, AudioChannelLayout>;

class DownmixFoldDataTest : public ::testing::TestWithParam<DownmixDataTestParamFold>,
                            public DownmixEffectHelper {
  public:
    DownmixFoldDataTest() : mInputChannelLayout(std::get<FOLD_INPUT_LAYOUT>(GetParam())) {
        std::tie(mFactory, mDescriptor) = std::get<FOLD_INSTANCE_NAME>(GetParam());
    }

    void SetUp() override {
        SKIP_TEST_IF_DATA_UNSUPPORTED(mDescriptor.common.flags);
        ASSERT_NO_FATAL_FAILURE(SetUpDownmix(mInputChannelLayout));
        SKIP_TEST_IF_VERSION_UNSUPPORTED(mEffect, kMinDataTestHalVersion);
        if (!isLayoutValid(mInputChannelLayout)) {
            GTEST_SKIP() << "Layout not supported \n";
        }
        setDataTestParams(mInputChannelLayout,
                          AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                                  AudioChannelLayout::LAYOUT_STEREO));
    }

    void TearDown() override {
        SKIP_TEST_IF_DATA_UNSUPPORTED(mDescriptor.common.flags);
        TearDownDownmix();
    }

    void checkAtLeft(int32_t position) {
        for (size_t i = 0, j = position; i < mOutputBufferSize;
             i += mOutputChannelCount, j += mInputChannelCount) {
            // Validate Left channel has audio
            if (mInputBuffer[j] != 0) {
                ASSERT_NE(mOutputBuffer[i], 0);
            } else {
                // No change in output when input is 0
                ASSERT_EQ(mOutputBuffer[i], mInputBuffer[j]);
            }
            // Validate Right channel has no audio
            ASSERT_EQ(mOutputBuffer[i + 1], 0);
        }
    }

    void checkAtRight(int32_t position) {
        for (size_t i = 0, j = position; i < mOutputBufferSize;
             i += mOutputChannelCount, j += mInputChannelCount) {
            // Validate Left channel has no audio
            ASSERT_EQ(mOutputBuffer[i], 0) << " at " << i;
            // Validate Right channel has audio
            if (mInputBuffer[j] != 0) {
                ASSERT_NE(mOutputBuffer[i + 1], 0) << " at " << i;
            } else {
                // No change in output when input is 0
                ASSERT_EQ(mOutputBuffer[i + 1], mInputBuffer[j]) << " at " << i;
            }
        }
    }

    void checkAtCenter(size_t position) {
        for (size_t i = 0, j = position; i < mOutputBufferSize;
             i += mOutputChannelCount, j += mInputChannelCount) {
            // Validate both channels have audio
            if (mInputBuffer[j] != 0) {
                ASSERT_NE(mOutputBuffer[i], 0);
                ASSERT_NE(mOutputBuffer[i + 1], 0);

            } else {
                // No change in output when input is 0
                ASSERT_EQ(mOutputBuffer[i], mInputBuffer[j]);
                ASSERT_EQ(mOutputBuffer[i + 1], mInputBuffer[j]);
            }
        }
    }

    void validateOutput(int32_t channel, size_t position) {
        switch (channel) {
            case AudioChannelLayout::CHANNEL_FRONT_LEFT:
            case AudioChannelLayout::CHANNEL_BACK_LEFT:
            case AudioChannelLayout::CHANNEL_SIDE_LEFT:
            case AudioChannelLayout::CHANNEL_TOP_FRONT_LEFT:
            case AudioChannelLayout::CHANNEL_BOTTOM_FRONT_LEFT:
            case AudioChannelLayout::CHANNEL_TOP_BACK_LEFT:
            case AudioChannelLayout::CHANNEL_FRONT_WIDE_LEFT:
            case AudioChannelLayout::CHANNEL_TOP_SIDE_LEFT:
                ASSERT_NO_FATAL_FAILURE(checkAtLeft(position));
                break;

            case AudioChannelLayout::CHANNEL_FRONT_RIGHT:
            case AudioChannelLayout::CHANNEL_BACK_RIGHT:
            case AudioChannelLayout::CHANNEL_SIDE_RIGHT:
            case AudioChannelLayout::CHANNEL_TOP_FRONT_RIGHT:
            case AudioChannelLayout::CHANNEL_BOTTOM_FRONT_RIGHT:
            case AudioChannelLayout::CHANNEL_TOP_BACK_RIGHT:
            case AudioChannelLayout::CHANNEL_FRONT_WIDE_RIGHT:
            case AudioChannelLayout::CHANNEL_TOP_SIDE_RIGHT:
            case AudioChannelLayout::CHANNEL_LOW_FREQUENCY_2:
                ASSERT_NO_FATAL_FAILURE(checkAtRight(position));
                break;

            case AudioChannelLayout::CHANNEL_FRONT_CENTER:
            case AudioChannelLayout::CHANNEL_BACK_CENTER:
            case AudioChannelLayout::CHANNEL_TOP_FRONT_CENTER:
            case AudioChannelLayout::CHANNEL_BOTTOM_FRONT_CENTER:
            case AudioChannelLayout::CHANNEL_FRONT_LEFT_OF_CENTER:
            case AudioChannelLayout::CHANNEL_FRONT_RIGHT_OF_CENTER:
            case AudioChannelLayout::CHANNEL_TOP_CENTER:
            case AudioChannelLayout::CHANNEL_TOP_BACK_CENTER:
                ASSERT_NO_FATAL_FAILURE(checkAtCenter(position));
                break;

            case AudioChannelLayout::CHANNEL_LOW_FREQUENCY:
                // If CHANNEL_LOW_FREQUENCY_2 is supported
                if (mInputChannelLayout.get<AudioChannelLayout::layoutMask>() &
                    AudioChannelLayout::CHANNEL_LOW_FREQUENCY_2) {
                    // Validate that only Left channel has audio
                    ASSERT_NO_FATAL_FAILURE(checkAtLeft(position));
                } else {
                    // Validate that both channels have audio
                    ASSERT_NO_FATAL_FAILURE(checkAtCenter(position));
                }
                break;
        }
    }

    std::set<int32_t> getInputChannelLayouts() {
        std::set<int32_t> supportedChannels;
        int32_t layoutMask = mInputChannelLayout.get<AudioChannelLayout::layoutMask>();
        for (int32_t channel : kChannels) {
            if ((layoutMask & channel) == channel) {
                supportedChannels.insert(channel);
            }
        }
        return supportedChannels;
    }

    AudioChannelLayout mInputChannelLayout;
};

TEST_P(DownmixFoldDataTest, DownmixProcessData) {
    // Set FOLD type parameter
    ASSERT_NO_FATAL_FAILURE(setParameters(Downmix::Type::FOLD));

    // Get all the channels from input layout
    std::set<int32_t> supportedChannels = getInputChannelLayouts();

    for (int32_t channel : supportedChannels) {
        size_t position = std::distance(supportedChannels.begin(), supportedChannels.find(channel));
        generateInputBuffer(mInputBuffer, position, false /*isStripe*/,
                            mInputChannelCount /*channelCount*/, kMaxDownmixSample);
        ASSERT_NO_FATAL_FAILURE(
                processAndWriteToOutput(mInputBuffer, mOutputBuffer, mEffect, mOpenEffectReturn));
        validateOutput(channel, position);
        std::fill(mInputBuffer.begin(), mInputBuffer.end(), 0);
    }
}

enum StripParamName { STRIP_INSTANCE_NAME, STRIP_INPUT_LAYOUT };

using DownmixStripDataTestParam =
        std::tuple<std::pair<std::shared_ptr<IFactory>, Descriptor>, AudioChannelLayout>;

class DownmixStripDataTest : public ::testing::TestWithParam<DownmixStripDataTestParam>,
                             public DownmixEffectHelper {
  public:
    DownmixStripDataTest() : mInputChannelLayout(std::get<STRIP_INPUT_LAYOUT>(GetParam())) {
        std::tie(mFactory, mDescriptor) = std::get<STRIP_INSTANCE_NAME>(GetParam());
    }

    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(SetUpDownmix(mInputChannelLayout));
        SKIP_TEST_IF_VERSION_UNSUPPORTED(mEffect, kMinDataTestHalVersion);
        if (!isLayoutValid(mInputChannelLayout)) {
            GTEST_SKIP() << "Layout not supported \n";
        }
        setDataTestParams(mInputChannelLayout,
                          AudioChannelLayout::make<AudioChannelLayout::layoutMask>(
                                  AudioChannelLayout::LAYOUT_STEREO));
    }

    void TearDown() override { TearDownDownmix(); }

    void validateOutput() {
        ASSERT_EQ(mInputBufferSize, mInputBuffer.size());
        ASSERT_GE(mInputBufferSize, mOutputBufferSize);
        for (size_t i = 0, j = 0; i < mInputBufferSize && j < mOutputBufferSize;
             i += mInputChannelCount, j += mOutputChannelCount) {
            ASSERT_EQ(mOutputBuffer[j], mInputBuffer[i]);
            ASSERT_EQ(mOutputBuffer[j + 1], mInputBuffer[i + 1]);
        }
    }

    AudioChannelLayout mInputChannelLayout;
};

TEST_P(DownmixStripDataTest, DownmixProcessData) {
    // Set STRIP type parameter
    ASSERT_NO_FATAL_FAILURE(setParameters(Downmix::Type::STRIP));

    // Generate input buffer, call process and compare outputs
    generateInputBuffer(mInputBuffer, 0 /*position*/, true /*isStripe*/,
                        mInputChannelCount /*channelCount*/, kMaxDownmixSample);
    ASSERT_NO_FATAL_FAILURE(
            processAndWriteToOutput(mInputBuffer, mOutputBuffer, mEffect, mOpenEffectReturn));
    ASSERT_NO_FATAL_FAILURE(validateOutput());
}

INSTANTIATE_TEST_SUITE_P(
        DownmixTest, DownmixParamTest,
        ::testing::Combine(testing::ValuesIn(EffectFactoryHelper::getAllEffectDescriptors(
                                   IFactory::descriptor, getEffectTypeUuidDownmix())),
                           testing::ValuesIn(kTypeValues)),
        [](const testing::TestParamInfo<DownmixParamTest::ParamType>& info) {
            auto descriptor = std::get<PARAM_INSTANCE_NAME>(info.param).second;
            std::string type = std::to_string(static_cast<int>(std::get<PARAM_TYPE>(info.param)));
            std::string name = getPrefix(descriptor) + "_type_" + type;
            std::replace_if(
                    name.begin(), name.end(), [](const char c) { return !std::isalnum(c); }, '_');
            return name;
        });

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(DownmixParamTest);

INSTANTIATE_TEST_SUITE_P(
        DownmixTest, DownmixFoldDataTest,
        ::testing::Combine(testing::ValuesIn(EffectFactoryHelper::getAllEffectDescriptors(
                                   IFactory::descriptor, getEffectTypeUuidDownmix())),
                           testing::ValuesIn(kLayoutValues)),
        [](const testing::TestParamInfo<DownmixFoldDataTest::ParamType>& info) {
            auto descriptor = std::get<FOLD_INSTANCE_NAME>(info.param).second;
            std::string layout = std::get<FOLD_INPUT_LAYOUT>(info.param).toString();
            std::string name = getPrefix(descriptor) + "_fold_layout_" + layout;
            std::replace_if(
                    name.begin(), name.end(), [](const char c) { return !std::isalnum(c); }, '_');
            return name;
        });

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(DownmixFoldDataTest);

INSTANTIATE_TEST_SUITE_P(
        DownmixTest, DownmixStripDataTest,
        ::testing::Combine(testing::ValuesIn(EffectFactoryHelper::getAllEffectDescriptors(
                                   IFactory::descriptor, getEffectTypeUuidDownmix())),
                           testing::ValuesIn(kLayoutValues)),
        [](const testing::TestParamInfo<DownmixStripDataTest::ParamType>& info) {
            auto descriptor = std::get<STRIP_INSTANCE_NAME>(info.param).second;
            std::string layout = std::get<STRIP_INPUT_LAYOUT>(info.param).toString();
            std::string name = getPrefix(descriptor) + "_strip_layout_" + layout;
            std::replace_if(
                    name.begin(), name.end(), [](const char c) { return !std::isalnum(c); }, '_');
            return name;
        });

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(DownmixStripDataTest);

static inline int test_acn_mask_to_channel_count(const AudioChannelLayout& layout) {
    return layout.get<AudioChannelLayout::acnMask>() & 0xFF;
}
static inline bool test_acn_mask_is_horizontal(const AudioChannelLayout& layout) {
    return ((layout.get<AudioChannelLayout::acnMask>() >> 8) & 0xF) ==
           static_cast<int>(AudioChannelLayout::Ambisonics::SourceLayout::HORIZONTAL);
}
static inline int test_acn_mask_to_order(const AudioChannelLayout& layout) {
    int count = test_acn_mask_to_channel_count(layout);
    if (test_acn_mask_is_horizontal(layout)) {
        return (count - 1) / 2;
    } else {
        return audio_acn_int_sqrt(count) - 1;
    }
}

static const AudioChannelLayout kAcnOrder1 =
        aidl::android::hardware::audio::common::makeAcnAudioChannelLayout(
                AudioChannelLayout::Ambisonics::SourceLayout::FULL_SPHERE, 4);
static const AudioChannelLayout kAcnOrder1Hrz =
        aidl::android::hardware::audio::common::makeAcnAudioChannelLayout(
                AudioChannelLayout::Ambisonics::SourceLayout::HORIZONTAL, 3);
static const AudioChannelLayout kAcnOrder2 =
        aidl::android::hardware::audio::common::makeAcnAudioChannelLayout(
                AudioChannelLayout::Ambisonics::SourceLayout::FULL_SPHERE, 9);
static const AudioChannelLayout kAcnOrder2Hrz =
        aidl::android::hardware::audio::common::makeAcnAudioChannelLayout(
                AudioChannelLayout::Ambisonics::SourceLayout::HORIZONTAL, 5);

static const std::vector<std::pair<AudioChannelLayout, AudioChannelLayout>> kAcnTransitions = {
        {kAcnOrder2, kAcnOrder2Hrz},     // Full to Hrz (downmix)
        {kAcnOrder2Hrz, kAcnOrder2},     // Hrz to Full (upmix/padding)
        {kAcnOrder2, kAcnOrder1},        // Order 2 to Order 1 (downmix)
        {kAcnOrder1, kAcnOrder2},        // Order 1 to Order 2 (upmix/padding)
        {kAcnOrder2Hrz, kAcnOrder1Hrz},  // Order 2 Hrz to Order 1 Hrz (downmix)
        {kAcnOrder1Hrz, kAcnOrder2Hrz},  // Order 1 Hrz to Order 2 Hrz (upmix/padding)
};

using DownmixAcnDataTestParam =
        std::tuple<std::pair<std::shared_ptr<IFactory>, Descriptor>,
                   std::pair<AudioChannelLayout, AudioChannelLayout>, Downmix::Type>;

class DownmixAcnDataTest : public ::testing::TestWithParam<DownmixAcnDataTestParam>,
                           public DownmixEffectHelper {
  public:
    DownmixAcnDataTest() {
        std::tie(mFactory, mDescriptor) = std::get<0>(GetParam());
        mInputLayout = std::get<1>(GetParam()).first;
        mOutputLayout = std::get<1>(GetParam()).second;
        mType = std::get<2>(GetParam());
    }

    void SetUp() override {
        SKIP_TEST_IF_DATA_UNSUPPORTED(mDescriptor.common.flags);
        SKIP_TEST_IF_VERSION_UNSUPPORTED(mFactory, kMinAcnTestHalVersion);
        ASSERT_NO_FATAL_FAILURE(SetUpDownmix(mInputLayout, mOutputLayout));
        setDataTestParams(mInputLayout, mOutputLayout);
    }

    void TearDown() override {
        SKIP_TEST_IF_DATA_UNSUPPORTED(mDescriptor.common.flags);
        TearDownDownmix();
    }

    void validateOutput() {
        const int in_order = test_acn_mask_to_order(mInputLayout);
        const bool in_hrz = test_acn_mask_is_horizontal(mInputLayout);
        const bool out_hrz = test_acn_mask_is_horizontal(mOutputLayout);

        auto present = [](int l, int m, int order, bool hrz) {
            if (l > order) return false;
            if (hrz) {
                return (l == 0 && m == 0) || (std::abs(m) == l);
            }
            return true;
        };

        auto test_index_to_lm = [](int idx, bool is_hrz, int& l, int& m) {
            if (is_hrz) {
                if (idx == 0) {
                    l = 0;
                    m = 0;
                } else {
                    l = (idx + 1) / 2;
                    m = (idx % 2 == 1) ? -l : l;
                }
            } else {
                l = audio_acn_int_sqrt(idx);
                m = idx - l * l - l;
            }
        };

        auto test_lm_to_index = [](int l, int m, bool is_hrz) {
            if (is_hrz) {
                if (l == 0) return 0;
                return 2 * l + (m < 0 ? -1 : 0);
            } else {
                return l * l + l + m;
            }
        };

        std::vector<int> mapping(mOutputChannelCount);
        for (size_t dst_idx = 0; dst_idx < mOutputChannelCount; ++dst_idx) {
            int l, m;
            test_index_to_lm(dst_idx, out_hrz, l, m);
            if (present(l, m, in_order, in_hrz)) {
                mapping[dst_idx] = test_lm_to_index(l, m, in_hrz);
            } else {
                mapping[dst_idx] = -1;
            }
        }

        for (size_t f = 0; f < kFrameCount; ++f) {
            for (size_t c = 0; c < mOutputChannelCount; ++c) {
                float expected = 0.f;
                int src_idx = mapping[c];
                if (src_idx >= 0) {
                    expected = mInputBuffer[f * mInputChannelCount + src_idx];
                }
                ASSERT_NEAR(expected, mOutputBuffer[f * mOutputChannelCount + c], 0.0001)
                        << "Mismatch at frame " << f << ", channel " << c;
            }
        }
    }

    AudioChannelLayout mInputLayout;
    AudioChannelLayout mOutputLayout;
    Downmix::Type mType;
};

TEST_P(DownmixAcnDataTest, DownmixProcessData) {
    ASSERT_NO_FATAL_FAILURE(setParameters(mType));

    for (size_t i = 0; i < mInputBufferSize; ++i) {
        mInputBuffer[i] = (i % 10) * 0.1f;
    }

    ASSERT_NO_FATAL_FAILURE(
            processAndWriteToOutput(mInputBuffer, mOutputBuffer, mEffect, mOpenEffectReturn));
    ASSERT_NO_FATAL_FAILURE(validateOutput());
}

INSTANTIATE_TEST_SUITE_P(
        DownmixTest, DownmixAcnDataTest,
        ::testing::Combine(testing::ValuesIn(EffectFactoryHelper::getAllEffectDescriptors(
                                   IFactory::descriptor, getEffectTypeUuidDownmix())),
                           testing::ValuesIn(kAcnTransitions), testing::ValuesIn(kTypeValues)),
        [](const testing::TestParamInfo<DownmixAcnDataTest::ParamType>& info) {
            auto descriptor = std::get<0>(info.param).second;
            auto transition = std::get<1>(info.param);
            Downmix::Type type = std::get<2>(info.param);
            std::string in_layout =
                    std::to_string(transition.first.get<AudioChannelLayout::acnMask>());
            std::string out_layout =
                    std::to_string(transition.second.get<AudioChannelLayout::acnMask>());
            std::string name = getPrefix(descriptor) + "_acn_transition_" + in_layout + "_to_" +
                               out_layout + "_type_" +
                               aidl::android::hardware::audio::effect::toString(type);
            std::replace_if(
                    name.begin(), name.end(), [](const char c) { return !std::isalnum(c); }, '_');
            return name;
        });

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(DownmixAcnDataTest);

using DownmixNegativeTestParam = std::pair<std::shared_ptr<IFactory>, Descriptor>;

class DownmixNegativeTest : public ::testing::TestWithParam<DownmixNegativeTestParam>,
                            public DownmixEffectHelper {
  public:
    DownmixNegativeTest() { std::tie(mFactory, mDescriptor) = GetParam(); }

    void SetUp() override { SKIP_TEST_IF_VERSION_UNSUPPORTED(mFactory, kMinAcnTestHalVersion); }
};

TEST_P(DownmixNegativeTest, InvalidOutputLayout) {
    ASSERT_NO_FATAL_FAILURE(SetUpDownmix(kAcnOrder1, makeLayout(AudioChannelLayout::LAYOUT_STEREO),
                                         expectedStatusForInvalidArgs(mFactory)));
}

TEST_P(DownmixNegativeTest, MismatchedLayouts) {
    ASSERT_NO_FATAL_FAILURE(SetUpDownmix(makeLayout(AudioChannelLayout::LAYOUT_5POINT1), kAcnOrder1,
                                         expectedStatusForInvalidArgs(mFactory)));
}

INSTANTIATE_TEST_SUITE_P(DownmixTest, DownmixNegativeTest,
                         testing::ValuesIn(EffectFactoryHelper::getAllEffectDescriptors(
                                 IFactory::descriptor, getEffectTypeUuidDownmix())),
                         [](const testing::TestParamInfo<DownmixNegativeTest::ParamType>& info) {
                             Descriptor descriptor = info.param.second;
                             std::string name = getPrefix(descriptor);
                             std::replace_if(
                                     name.begin(), name.end(),
                                     [](const char c) { return !std::isalnum(c); }, '_');
                             return name;
                         });

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(DownmixNegativeTest);

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    ::testing::UnitTest::GetInstance()->listeners().Append(new TestExecutionTracer());
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();
    return RUN_ALL_TESTS();
}
