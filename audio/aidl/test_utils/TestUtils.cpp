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

#define LOG_TAG "TestUtils"
#include <android-base/logging.h>
#include <android-base/properties.h>

#include "TestUtils.h"

namespace android::hardware::audio::common::testing {

bool isEmulator() {
    if (::android::base::GetBoolProperty("ro.boot.qemu", false)) {
        return true;
    }
    const std::string deviceStr = ::android::base::GetProperty("ro.product.device", "");
    const std::string modelStr = ::android::base::GetProperty("ro.product.model", "");
    const std::string nameStr = ::android::base::GetProperty("ro.product.name", "");
    const std::string hardwareStr = ::android::base::GetProperty("ro.hardware", "");

    return deviceStr.rfind("vsoc_", 0) == 0 || modelStr.rfind("Cuttlefish ", 0) == 0 ||
           nameStr.rfind("cf_", 0) == 0 || nameStr.rfind("aosp_cf_", 0) == 0 ||
           hardwareStr.find("goldfish") != std::string::npos ||
           hardwareStr.find("ranchu") != std::string::npos ||
           hardwareStr.find("cutf_cvm") != std::string::npos ||
           hardwareStr.find("starfish") != std::string::npos;
}

HalDeathRecipient::HalDeathRecipient(const ::ndk::SpAIBinder& binder)
    : mBinder(binder), mRecipient(AIBinder_DeathRecipient_new(&binderDiedCallback)) {}

HalDeathRecipient::~HalDeathRecipient() {
    if (mBinder.get() != nullptr && mRecipient.get() != nullptr) {
        AIBinder_unlinkToDeath(mBinder.get(), mRecipient.get(), this);
    }
}

binder_status_t HalDeathRecipient::linkToDeath() {
    return AIBinder_linkToDeath(mBinder.get(), mRecipient.get(), this);
}

void HalDeathRecipient::setIgnore(bool ignore) {
    mIgnore = ignore;
}

bool HalDeathRecipient::hasDied() const {
    return mHasDied;
}

void HalDeathRecipient::binderDiedCallback(void* cookie) {
    HalDeathRecipient* self = static_cast<HalDeathRecipient*>(cookie);
    self->binderDied();
}

void HalDeathRecipient::binderDied() {
    LOG(INFO) << "HalDeathRecipient::binderDied entering";
    if (!mIgnore) {
        LOG(ERROR) << "HAL service died unexpectedly (detected by death recipient)";
        mHasDied = true;
        sHalCrashed = true;
        ADD_FAILURE() << "HAL service died unexpectedly";
    } else {
        LOG(INFO) << "HAL service died, but ignoring (expected)";
    }
}

namespace detail {
void TestExecutionTracer::OnTestStart(const ::testing::TestInfo& test_info) {
    TraceTestState("Started", test_info);
}

void TestExecutionTracer::OnTestEnd(const ::testing::TestInfo& test_info) {
    TraceTestState("Completed", test_info);
}

void TestExecutionTracer::OnTestPartResult(const ::testing::TestPartResult& result) {
    LOG(INFO) << result;
}

void TestExecutionTracer::TraceTestState(const std::string& state,
                                         const ::testing::TestInfo& test_info) {
    LOG(INFO) << state << " " << test_info.test_suite_name() << "::" << test_info.name();
}

}  // namespace detail
}  // namespace android::hardware::audio::common::testing
