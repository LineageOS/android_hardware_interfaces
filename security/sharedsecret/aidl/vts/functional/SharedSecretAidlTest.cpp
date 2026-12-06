/*
 * Copyright (C) 2020 The Android Open Source Project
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

#define LOG_TAG "sharedsecret_test"
#include <android-base/logging.h>

#include <aidl/Vintf.h>
#include <aidl/android/hardware/security/keymint/ErrorCode.h>
#include <aidl/android/hardware/security/sharedsecret/ISharedSecret.h>
#include <android/binder_manager.h>
#include <android/content/pm/IPackageManagerNative.h>
#include <binder/IServiceManager.h>
#include <gtest/gtest.h>
#include <vendorsupport/api_level.h>
#include <algorithm>
#include <memory>
#include <vector>

namespace aidl::android::hardware::security::sharedsecret::test {
using ::aidl::android::hardware::security::keymint::ErrorCode;
using ::std::shared_ptr;
using ::std::unique_ptr;
using ::std::vector;
using Status = ::ndk::ScopedAStatus;
using ::android::defaultServiceManager;
using ::android::IBinder;
using ::android::interface_cast;
using ::android::IServiceManager;
using ::android::sp;
using ::android::String16;
using ::android::content::pm::IPackageManagerNative;

sp<IPackageManagerNative> getPackageManagerNative() {
    sp<IServiceManager> sm(defaultServiceManager());
    sp<IBinder> binder(sm->waitForService(String16("package_native")));
    if (binder == nullptr) {
        GTEST_LOG_(ERROR) << "waitForService package_native failed";
        return nullptr;
    }
    return interface_cast<IPackageManagerNative>(binder);
}

bool check_strongbox_keystore(int version = 0) {
    auto packageMgr = getPackageManagerNative();
    if (packageMgr == nullptr) return false;
    bool hasFeature = false;
    auto status = packageMgr->hasSystemFeature(String16("android.hardware.strongbox_keystore"),
                                               version, &hasFeature);
    if (!status.isOk()) {
        GTEST_LOG_(ERROR) << "hasSystemFeature('android.hardware.strongbox_keystore', " << version
                          << ") failed: " << status;
        return false;
    }
    return hasFeature;
}

class SharedSecretWrapper {
  public:
    virtual ~SharedSecretWrapper() = default;
    virtual Status getSharedSecretParameters(SharedSecretParameters* params) = 0;
    virtual Status computeSharedSecret(const vector<SharedSecretParameters>& params,
                                       vector<uint8_t>* sharingCheck) = 0;
};

class V1Wrapper : public SharedSecretWrapper {
  public:
    V1Wrapper(shared_ptr<ISharedSecret> service) : service_(service) {}
    Status getSharedSecretParameters(SharedSecretParameters* params) override {
        return service_->getSharedSecretParameters(params);
    }
    Status computeSharedSecret(const vector<SharedSecretParameters>& params,
                               vector<uint8_t>* sharingCheck) override {
        return service_->computeSharedSecret(params, sharingCheck);
    }

  private:
    shared_ptr<ISharedSecret> service_;
};

template <class F>
class final_action {
  public:
    explicit final_action(F f) : f_(std::move(f)) {}
    ~final_action() { f_(); }

  private:
    F f_;
};

template <class F>
inline final_action<F> finally(const F& f) {
    return final_action<F>(f);
}

class SharedSecretAidlTestBase : public ::testing::Test {
  public:
    struct GetParamsResult {
        ErrorCode error;
        SharedSecretParameters params;
        auto tie() { return std::tie(error, params); }
    };

    struct ComputeResult {
        ErrorCode error;
        vector<uint8_t> sharing_check;
        auto tie() { return std::tie(error, sharing_check); }
    };

    GetParamsResult getSharedSecretParameters(SharedSecretWrapper* wrapper) {
        SharedSecretParameters params;
        auto status = wrapper->getSharedSecretParameters(&params);
        auto error = GetReturnErrorCode(status);
        if (status.isOk()) {
            EXPECT_TRUE(params.seed.size() == 0 || params.seed.size() == 32);
            EXPECT_TRUE(params.nonce.size() == 32);
        }

        GetParamsResult result;
        result.tie() = std::tie(error, params);
        return result;
    }

    vector<SharedSecretParameters> getAllSharedSecretParameters(
            const vector<unique_ptr<SharedSecretWrapper>>& wrappers) {
        vector<SharedSecretParameters> paramsVec;
        for (auto& wrapper : wrappers) {
            auto result = getSharedSecretParameters(wrapper.get());
            EXPECT_EQ(ErrorCode::OK, result.error);
            if (result.error == ErrorCode::OK) paramsVec.push_back(std::move(result.params));
        }
        return paramsVec;
    }

    ComputeResult computeSharedSecret(SharedSecretWrapper* wrapper,
                                      const vector<SharedSecretParameters>& params) {
        std::vector<uint8_t> sharingCheck;
        auto error = GetReturnErrorCode(wrapper->computeSharedSecret(params, &sharingCheck));
        ComputeResult result;
        result.tie() = std::tie(error, sharingCheck);
        return result;
    }

    vector<ComputeResult> computeAllSharedSecrets(
            const vector<unique_ptr<SharedSecretWrapper>>& wrappers,
            const vector<SharedSecretParameters>& params) {
        vector<ComputeResult> result;
        for (auto& wrapper : wrappers) {
            result.push_back(computeSharedSecret(wrapper.get(), params));
        }
        return result;
    }

    vector<vector<uint8_t>> copyNonces(const vector<SharedSecretParameters>& paramsVec) {
        vector<vector<uint8_t>> nonces;
        for (auto& param : paramsVec) {
            nonces.push_back(param.nonce);
        }
        return nonces;
    }

    void verifyResponses(const vector<uint8_t>& expected, const vector<ComputeResult>& responses) {
        for (auto& response : responses) {
            EXPECT_EQ(ErrorCode::OK, response.error);
            EXPECT_EQ(expected, response.sharing_check) << "Sharing check values should match.";
        }
    }

    ErrorCode GetReturnErrorCode(const Status& result) {
        if (result.isOk()) return ErrorCode::OK;
        if (result.getExceptionCode() == EX_SERVICE_SPECIFIC) {
            return static_cast<ErrorCode>(result.getServiceSpecificError());
        }
        return ErrorCode::UNKNOWN_ERROR;
    }

    static shared_ptr<ISharedSecret> getSharedSecretService(const char* name) {
        if (AServiceManager_isDeclared(name)) {
            ::ndk::SpAIBinder binder(AServiceManager_waitForService(name));
            return ISharedSecret::fromBinder(binder);
        }
        return nullptr;
    }

    const vector<shared_ptr<ISharedSecret>>& allSharedSecrets() { return allSharedSecrets_; }

    static void SetUpTestCase() {
        allSharedSecrets_.clear();
        auto names = ::android::getAidlHalInstanceNames(ISharedSecret::descriptor);
        for (const auto& name : names) {
            auto servicePtr = getSharedSecretService(name.c_str());
            if (servicePtr != nullptr) allSharedSecrets_.push_back(std::move(servicePtr));
        }
    }

    static void TearDownTestCase() {}
    void SetUp() override {}
    void TearDown() override {}

    void runGetParametersTest(const vector<unique_ptr<SharedSecretWrapper>>& wrappers) {
        for (auto& wrapper : wrappers) {
            auto result1 = getSharedSecretParameters(wrapper.get());
            EXPECT_EQ(ErrorCode::OK, result1.error);
            auto result2 = getSharedSecretParameters(wrapper.get());
            EXPECT_EQ(ErrorCode::OK, result2.error);
            ASSERT_EQ(result1.params.seed, result2.params.seed)
                    << "A given shared secret service should always return the same seed.";
            ASSERT_EQ(result1.params.nonce, result2.params.nonce)
                    << "A given shared secret service should always return the same nonce until "
                       "restart.";
        }
    }

    void runComputeSharedSecretTest(const vector<unique_ptr<SharedSecretWrapper>>& wrappers) {
        auto params = getAllSharedSecretParameters(wrappers);
        ASSERT_EQ(wrappers.size(), params.size())
                << "One or more shared secret services failed to provide parameters.";
        auto nonces = copyNonces(params);
        EXPECT_EQ(wrappers.size(), nonces.size());
        std::sort(nonces.begin(), nonces.end());
        nonces.erase(std::unique(nonces.begin(), nonces.end()), nonces.end());
        EXPECT_EQ(wrappers.size(), nonces.size());

        auto responses = computeAllSharedSecrets(wrappers, params);
        ASSERT_GT(responses.size(), 0U);
        verifyResponses(responses[0].sharing_check, responses);

        // Do it a second time.  Should get the same answers.
        params = getAllSharedSecretParameters(wrappers);
        ASSERT_EQ(wrappers.size(), params.size())
                << "One or more shared secret services failed to provide parameters.";

        responses = computeAllSharedSecrets(wrappers, params);
        ASSERT_GT(responses.size(), 0U);
        ASSERT_EQ(32U, responses[0].sharing_check.size());
        verifyResponses(responses[0].sharing_check, responses);
    }

    void runComputeSharedSecretCorruptNonceTest(
            const vector<unique_ptr<SharedSecretWrapper>>& wrappers) {
        auto fixup_hmac = finally([&]() {
            computeAllSharedSecrets(wrappers, getAllSharedSecretParameters(wrappers));
        });

        auto params = getAllSharedSecretParameters(wrappers);
        ASSERT_EQ(wrappers.size(), params.size())
                << "One or more shared secret services failed to provide parameters.";

        // All should be well in the normal case
        auto responses = computeAllSharedSecrets(wrappers, params);

        ASSERT_GT(responses.size(), 0U);
        vector<uint8_t> correct_response = responses[0].sharing_check;
        verifyResponses(correct_response, responses);

        // Pick a random param, a random byte within the param's nonce, and a random bit within
        // the byte.  Flip that bit.
        size_t param_to_tweak = rand() % params.size();
        uint8_t byte_to_tweak = rand() % sizeof(params[param_to_tweak].nonce);
        uint8_t bit_to_tweak = rand() % 8;
        params[param_to_tweak].nonce[byte_to_tweak] ^= (1 << bit_to_tweak);

        responses = computeAllSharedSecrets(wrappers, params);
        for (size_t i = 0; i < responses.size(); ++i) {
            if (i == param_to_tweak) {
                EXPECT_EQ(ErrorCode::INVALID_ARGUMENT, responses[i].error)
                        << "Shared secret service that provided tweaked param should fail to "
                           "compute shared secret";
            } else {
                EXPECT_EQ(ErrorCode::OK, responses[i].error) << "Others should succeed";
                EXPECT_NE(correct_response, responses[i].sharing_check)
                        << "Others should calculate a different shared secret, due to the tweaked "
                           "nonce.";
            }
        }
    }

    void runComputeSharedSecretShortNonceTest(
            const vector<unique_ptr<SharedSecretWrapper>>& wrappers) {
        auto fixup_hmac = finally([&]() {
            computeAllSharedSecrets(wrappers, getAllSharedSecretParameters(wrappers));
        });

        auto params = getAllSharedSecretParameters(wrappers);
        ASSERT_EQ(wrappers.size(), params.size())
                << "One or more shared secret services failed to provide parameters.";

        // All should be well in the normal case
        auto responses = computeAllSharedSecrets(wrappers, params);

        ASSERT_GT(responses.size(), 0U);
        vector<uint8_t> correct_response = responses[0].sharing_check;
        verifyResponses(correct_response, responses);

        // Pick a random param and shorten that nonce by one.
        size_t param_to_tweak = rand() % params.size();
        auto& to_tweak = params[param_to_tweak].nonce;
        ASSERT_TRUE(to_tweak.size() == 32);
        to_tweak.resize(31);

        responses = computeAllSharedSecrets(wrappers, params);
        for (size_t i = 0; i < responses.size(); ++i) {
            if (i == param_to_tweak) {
                EXPECT_EQ(ErrorCode::INVALID_ARGUMENT, responses[i].error)
                        << "Shared secret service that provided tweaked param should fail to "
                           "compute shared secret";
            } else {
                // Other services *may* succeed, or may notice the invalid size for the nonce.
                // However, if another service completes the computation, it should get the 'wrong'
                // answer.
                if (responses[i].error == ErrorCode::OK) {
                    EXPECT_NE(correct_response, responses[i].sharing_check)
                            << "Others should calculate a different shared secret, due to the "
                               "tweaked nonce.";
                } else {
                    EXPECT_EQ(ErrorCode::INVALID_ARGUMENT, responses[i].error);
                }
            }
        }
    }

    void runComputeSharedSecretCorruptSeedTest(
            const vector<unique_ptr<SharedSecretWrapper>>& wrappers) {
        auto fixup_hmac = finally([&]() {
            computeAllSharedSecrets(wrappers, getAllSharedSecretParameters(wrappers));
        });
        auto params = getAllSharedSecretParameters(wrappers);
        ASSERT_EQ(wrappers.size(), params.size())
                << "One or more shared secret service failed to provide parameters.";

        // All should be well in the normal case
        auto responses = computeAllSharedSecrets(wrappers, params);

        ASSERT_GT(responses.size(), 0U);
        vector<uint8_t> correct_response = responses[0].sharing_check;
        verifyResponses(correct_response, responses);

        // Pick a random param and modify the seed.
        auto param_to_tweak = rand() % params.size();
        auto& to_tweak = params[param_to_tweak].seed;
        ASSERT_TRUE(to_tweak.size() == 32 || to_tweak.size() == 0);
        if (!to_tweak.size()) {
            to_tweak.resize(32);  // Contents don't matter; a little randomization is nice.
        }
        to_tweak[0]++;

        responses = computeAllSharedSecrets(wrappers, params);
        for (size_t i = 0; i < responses.size(); ++i) {
            if (i == param_to_tweak) {
                EXPECT_EQ(ErrorCode::INVALID_ARGUMENT, responses[i].error)
                        << "Shared secret service that provided tweaked param should fail to "
                           "compute shared secret";
            } else {
                EXPECT_EQ(ErrorCode::OK, responses[i].error) << "Others should succeed";
                EXPECT_NE(correct_response, responses[i].sharing_check)
                        << "Others should calculate a different shared secret, due to the tweaked "
                           "seed.";
            }
        }
    }

    void runComputeSharedSecretShortSeedTest(
            const vector<unique_ptr<SharedSecretWrapper>>& wrappers) {
        auto fixup_hmac = finally([&]() {
            computeAllSharedSecrets(wrappers, getAllSharedSecretParameters(wrappers));
        });
        auto params = getAllSharedSecretParameters(wrappers);
        ASSERT_EQ(wrappers.size(), params.size())
                << "One or more shared secret service failed to provide parameters.";

        // All should be well in the normal case
        auto responses = computeAllSharedSecrets(wrappers, params);

        ASSERT_GT(responses.size(), 0U);
        vector<uint8_t> correct_response = responses[0].sharing_check;
        verifyResponses(correct_response, responses);

        // Pick a random param and modify the seed to be of (invalid) length 31.
        auto param_to_tweak = rand() % params.size();
        auto& to_tweak = params[param_to_tweak].seed;
        ASSERT_TRUE(to_tweak.size() == 32 || to_tweak.size() == 0);
        to_tweak.resize(31);

        responses = computeAllSharedSecrets(wrappers, params);
        for (size_t i = 0; i < responses.size(); ++i) {
            if (i == param_to_tweak) {
                EXPECT_EQ(ErrorCode::INVALID_ARGUMENT, responses[i].error)
                        << "Shared secret service that provided tweaked param should fail to "
                           "compute shared secret";
            } else {
                // Other services *may* succeed, or may notice the invalid size for the seed.
                // However, if another service completes the computation, it should get the 'wrong'
                // answer.
                if (responses[i].error == ErrorCode::OK) {
                    EXPECT_NE(correct_response, responses[i].sharing_check)
                            << "Others should calculate a different shared secret, due to the "
                               "tweaked seed.";
                } else {
                    EXPECT_EQ(ErrorCode::INVALID_ARGUMENT, responses[i].error);
                }
            }
        }
    }

    static vector<unique_ptr<SharedSecretWrapper>> getV1Wrappers() {
        vector<unique_ptr<SharedSecretWrapper>> wrappers;
        for (auto& service : allSharedSecrets_) {
            wrappers.push_back(std::make_unique<V1Wrapper>(service));
        }
        return wrappers;
    }

  private:
    static vector<shared_ptr<ISharedSecret>> allSharedSecrets_;
};

vector<shared_ptr<ISharedSecret>> SharedSecretAidlTestBase::allSharedSecrets_;

class SharedSecretAidlTest
    : public SharedSecretAidlTestBase,
      public ::testing::WithParamInterface<vector<unique_ptr<SharedSecretWrapper>> (*)()> {
  protected:
    vector<unique_ptr<SharedSecretWrapper>> wrappers;

    void SetUp() override {
        SharedSecretAidlTestBase::SetUp();
        wrappers = GetParam()();
        if (wrappers.empty()) {
            GTEST_SKIP() << "No wrappers available";
        }
    }
};

TEST_P(SharedSecretAidlTest, GetParameters) {
    runGetParametersTest(wrappers);
}

TEST_P(SharedSecretAidlTest, ComputeSharedSecret) {
    runComputeSharedSecretTest(wrappers);
}

TEST_P(SharedSecretAidlTest, ComputeSharedSecretCorruptNonce) {
    runComputeSharedSecretCorruptNonceTest(wrappers);
}

TEST_P(SharedSecretAidlTest, ComputeSharedSecretShortNonce) {
    runComputeSharedSecretShortNonceTest(wrappers);
}

TEST_P(SharedSecretAidlTest, ComputeSharedSecretCorruptSeed) {
    runComputeSharedSecretCorruptSeedTest(wrappers);
}

TEST_P(SharedSecretAidlTest, ComputeSharedSecretShortSeed) {
    runComputeSharedSecretShortSeedTest(wrappers);
}

INSTANTIATE_TEST_SUITE_P(V1, SharedSecretAidlTest,
                         ::testing::Values(SharedSecretAidlTestBase::getV1Wrappers));

TEST_F(SharedSecretAidlTestBase, ServicePresenceRequirements) {
    if (AVendorSupport_getVendorApiLevel() < AVendorSupport_getVendorApiLevelOf(38)) {
        GTEST_SKIP() << "ServicePresenceRequirements test applies only to 27Q2 VSR and newer.";
    }

    std::string default_name = std::string(ISharedSecret::descriptor) + "/default";
    std::string strongbox_name = std::string(ISharedSecret::descriptor) + "/strongbox";

    // 1. For all devices, a /default instance exists.
    bool has_default = AServiceManager_isDeclared(default_name.c_str());
    ASSERT_TRUE(has_default) << "A '/default' instance of ISharedSecret must exist.";

    // 2. For a device declaring FEATURE_STRONGBOX_KEYSTORE, a /strongbox instance exists.
    bool has_strongbox_feature = check_strongbox_keystore();
    if (has_strongbox_feature) {
        bool has_strongbox = AServiceManager_isDeclared(strongbox_name.c_str());
        ASSERT_TRUE(has_strongbox)
                << "Device declares FEATURE_STRONGBOX_KEYSTORE but is missing '/strongbox' "
                   "instance of ISharedSecret.";
    }
}

}  // namespace aidl::android::hardware::security::sharedsecret::test

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
