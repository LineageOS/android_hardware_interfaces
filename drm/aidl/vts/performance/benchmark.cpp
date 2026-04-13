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

#define LOG_TAG "drm_hal_benchmark"

#include <getopt.h>
#include <iostream>

#include <aidlcommonsupport/NativeHandle.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/sharedmem.h>
#include <cutils/native_handle.h>
#include <log/log.h>
#include <openssl/aes.h>

#include <benchmark/benchmark.h>

#include <aidl/android/hardware/drm/DecryptArgs.h>
#include <aidl/android/hardware/drm/DestinationBuffer.h>
#include <aidl/android/hardware/drm/ICryptoPlugin.h>
#include <aidl/android/hardware/drm/IDrmFactory.h>
#include <aidl/android/hardware/drm/IDrmPlugin.h>
#include <aidl/android/hardware/drm/KeyRequest.h>
#include <aidl/android/hardware/drm/KeyRequestType.h>
#include <aidl/android/hardware/drm/KeySetId.h>
#include <aidl/android/hardware/drm/KeyType.h>
#include <aidl/android/hardware/drm/Mode.h>
#include <aidl/android/hardware/drm/Pattern.h>
#include <aidl/android/hardware/drm/ProvisionRequest.h>
#include <aidl/android/hardware/drm/ProvideProvisionResponseResult.h>
#include <aidl/android/hardware/drm/SecurityLevel.h>
#include <aidl/android/hardware/drm/SharedBuffer.h>
#include <aidl/android/hardware/drm/Status.h>
#include <aidl/android/hardware/drm/SubSample.h>
#include <aidl/android/hardware/drm/Uuid.h>

#include "drm_hal_vendor_module_api.h"
#include "vendor_modules.h"

using namespace aidl::android::hardware::drm;

using std::cerr;
using std::cout;
using std::endl;
using std::optional;
using std::string;
using std::unique_ptr;
using std::vector;

#define SMALL_MESSAGE_SIZE 64
#define MEDIUM_MESSAGE_SIZE 1024
#define LARGE_MESSAGE_SIZE 131072

const char* kDrmIface = "android.hardware.drm.IDrmFactory";

std::string HalBaseName(const std::string& fullname) {
    auto idx = fullname.find('/');
    if (idx == std::string::npos) {
        return fullname;
    }
    return fullname.substr(idx + 1);
}

std::string HalFullName(const std::string& iface, const std::string& basename) {
    return iface + '/' + basename;
}

class DrmBenchmarkWrapper {
  private:
    std::shared_ptr<IDrmFactory> drmFactory_;
    std::shared_ptr<IDrmPlugin> drmPlugin_;
    std::shared_ptr<ICryptoPlugin> cryptoPlugin_;
    unique_ptr<DrmHalVTSVendorModule_V1> vendorModule_;
    std::vector<DrmHalVTSVendorModule_V1::ContentConfiguration> contentConfigurations_;
    string service_name_;
    Uuid aidl_uuid_;
    std::vector<uint8_t> vendor_uuid_;
    SecurityLevel securityLevel_ = SecurityLevel::DEFAULT;

    DrmBenchmarkWrapper(std::shared_ptr<IDrmFactory> drmFactory,
                        unique_ptr<DrmHalVTSVendorModule_V1> vendorModule,
                        string service_name)
        : drmFactory_(drmFactory), vendorModule_(std::move(vendorModule)), service_name_(service_name) {
        contentConfigurations_ = vendorModule_->getContentConfigurations();
        vendor_uuid_ = vendorModule_->getUUID();
        std::array<uint8_t, 16> a;
        std::copy_n(vendor_uuid_.begin(), a.size(), a.begin());
        aidl_uuid_ = Uuid{a};

        std::string packageName("aidl.android.hardware.drm.benchmark");
        drmFactory_->createDrmPlugin(aidl_uuid_, packageName, &drmPlugin_);

        vector<uint8_t> initVec;
        drmFactory_->createCryptoPlugin(aidl_uuid_, initVec, &cryptoPlugin_);
    }

  public:
static DrmBenchmarkWrapper* newInstance(const std::string& service_name) {
#if defined(__LP64__)
        const char* kModulePath = "/data/local/tmp/64/lib";
#else
        const char* kModulePath = "/data/local/tmp/32/lib";
#endif
        drm_vts::VendorModules* vendorModules = new drm_vts::VendorModules(kModulePath);

        if (vendorModules->getPathList().size() == 0) {
            std::cerr << "WARNING: No vendor modules found in " << kModulePath << std::endl;
            return nullptr;
        }

        std::string halName = HalBaseName(service_name);
        DrmHalVTSVendorModule_V1* module = nullptr;
        if (halName == "clearkey" || halName == "default") {
            module = static_cast<DrmHalVTSVendorModule_V1*>(vendorModules->getModuleByName(halName));
        } else {
            module = static_cast<DrmHalVTSVendorModule_V1*>(vendorModules->getModuleByName(halName));
        }

        if (!module) {
             std::cerr << "WARNING: Could not load module for " << halName << std::endl;
             return nullptr;
        }
        unique_ptr<DrmHalVTSVendorModule_V1> vendorModule(module);

        const string drmInstance = HalFullName(kDrmIface, service_name);
        auto drmFactory = IDrmFactory::fromBinder(
                ::ndk::SpAIBinder(AServiceManager_waitForService(drmInstance.c_str())));
        if (!drmFactory) {
            std::cerr << "Error: unable to find drm factory service named " << drmInstance
                      << std::endl;
            return nullptr;
        }

        CryptoSchemes schemes{};
        auto ret = drmFactory->getSupportedCryptoSchemes(&schemes);

        std::array<uint8_t, 16> vendor_uuid_arr;
        std::vector<uint8_t> vendor_u_vec = vendorModule->getUUID();
        std::copy_n(vendor_u_vec.begin(), std::min(vendor_u_vec.size(), (size_t)16), vendor_uuid_arr.begin());
        Uuid uid{vendor_uuid_arr};
        if (!ret.isOk() || !std::count(schemes.uuids.begin(), schemes.uuids.end(), uid)) {
            std::cerr << "Crypto scheme not supported for " << drmInstance << std::endl;
            return nullptr;
        }

        return new DrmBenchmarkWrapper(drmFactory, std::move(vendorModule), service_name);
    }

    void setSecurityLevel(SecurityLevel level) {
        securityLevel_ = level;
    }

    bool isValid() const {
        return drmPlugin_ != nullptr && cryptoPlugin_ != nullptr;
    }

    std::shared_ptr<IDrmPlugin> getDrmPlugin() { return drmPlugin_; }
    std::shared_ptr<ICryptoPlugin> getCryptoPlugin() { return cryptoPlugin_; }
    DrmHalVTSVendorModule_V1* getVendorModule() { return vendorModule_.get(); }

    DrmHalVTSVendorModule_V1::ContentConfiguration getContent() const {
        if (!contentConfigurations_.empty()) {
            return contentConfigurations_[0];
        }
        return {};
    }

    string getServiceName() { return service_name_; }

    SecurityLevel getSecurityLevel() { return securityLevel_; }

    std::vector<uint8_t> openSession() {
        std::vector<uint8_t> sessionId;
        int attmpt = 0;
        while (attmpt++ < 3) {
            auto ret = drmPlugin_->openSession(securityLevel_, &sessionId);
            if(ret.getServiceSpecificError() == static_cast<int>(Status::ERROR_DRM_NOT_PROVISIONED)) {
                provision();
            } else if (ret.isOk()) {
                break;
            } else {
                break;
            }
        }
        return sessionId;
    }

    void closeSession(const std::vector<uint8_t>& sessionId) {
        drmPlugin_->closeSession(sessionId);
    }

    void provision() {
        std::string certificateType;
        std::string certificateAuthority;
        vector<uint8_t> provisionRequest;
        std::string defaultUrl;
        ProvisionRequest result;
        auto ret = drmPlugin_->getProvisionRequest(certificateType, certificateAuthority, &result);

        if (ret.isOk()) {
            provisionRequest = result.request;
            defaultUrl = result.defaultUrl;
        }

        if (provisionRequest.size() > 0) {
            vector<uint8_t> response =
                    vendorModule_->handleProvisioningRequest(provisionRequest, defaultUrl);
            ProvideProvisionResponseResult res;
            drmPlugin_->provideProvisionResponse(response, &res);
        }
    }

    std::vector<KeyValue> toAidlKeyedVector(const std::map<string, string>& params) {
        std::vector<KeyValue> stdKeyedVector;
        for (auto it = params.begin(); it != params.end(); ++it) {
            KeyValue keyValue;
            keyValue.key = it->first;
            keyValue.value = it->second;
            stdKeyedVector.push_back(keyValue);
        }
        return stdKeyedVector;
    }

    void getDecryptMemory(size_t size, size_t index, SharedBuffer& out) {
        out.bufferId = static_cast<int32_t>(index);
        out.offset = 0;
        out.size = static_cast<int64_t>(size);

        int fd = ASharedMemory_create("drmVtsSharedMemory", size);
        auto handle = native_handle_create(1, 0);
        handle->data[0] = fd;
        out.handle = ::android::makeToAidl(handle);

        cryptoPlugin_->setSharedBufferBase(out);
        native_handle_delete(handle);
    }

    std::array<uint8_t, 16> toStdArray(const vector<uint8_t>& vec) {
        std::array<uint8_t, 16> arr;
        size_t size = std::min(vec.size(), (size_t)16);
        std::copy_n(vec.begin(), size, arr.begin());
        return arr;
    }

};

DrmBenchmarkWrapper* drmBenchmark;

static void settings(benchmark::internal::Benchmark* benchmark) {
    benchmark->Unit(benchmark::kMicrosecond);
}

struct BenchmarkMetrics {
    benchmark::State& state_;

    // Runs at the START of the test
    BenchmarkMetrics(benchmark::State& state) : state_(state) {
        SecurityLevel level = drmBenchmark->getSecurityLevel();
        std::string level_str = "DEFAULT";
        if (level == SecurityLevel::SW_SECURE_CRYPTO) level_str = "L3";
        if (level == SecurityLevel::HW_SECURE_ALL) level_str = "L1";

        state_.SetLabel("hal:" + drmBenchmark->getServiceName() + " | level:" + level_str);
    }

    ~BenchmarkMetrics() {
        state_.counters["Total_Iterations"] = state_.iterations();
    }
};

static void BM_OpenCloseSession(benchmark::State& state) {
    BenchmarkMetrics metrics(state);
    for (auto _ : state) {
        auto sessionId = drmBenchmark->openSession();
        if (sessionId.size() == 0) {
            state.SkipWithError("Failed to open session");
            return;
        }
        drmBenchmark->closeSession(sessionId);
    }
}
BENCHMARK(BM_OpenCloseSession)->Apply(settings);

static void BM_GetKeyRequest(benchmark::State& state) {
    BenchmarkMetrics metrics(state);
    auto content = drmBenchmark->getContent();

    for (auto _ : state) {
        state.PauseTiming();
        auto sessionId = drmBenchmark->openSession();
        if (sessionId.size() == 0) {
            state.SkipWithError("Failed to open session");
            return;
        }
        state.ResumeTiming();

        KeyRequest result;
        auto ret = drmBenchmark->getDrmPlugin()->getKeyRequest(sessionId, content.initData, content.mimeType,
                                            KeyType::STREAMING, drmBenchmark->toAidlKeyedVector(content.optionalParameters),
                                            &result);
        if (!ret.isOk()) {
            state.SkipWithError("Failed to getKeyRequest");
            break;
        }

        state.PauseTiming();
        drmBenchmark->closeSession(sessionId);
        state.ResumeTiming();
    }
}
BENCHMARK(BM_GetKeyRequest)->Apply(settings);

static void BM_ProvideKeyResponse(benchmark::State& state) {
    BenchmarkMetrics metrics(state);
    auto content = drmBenchmark->getContent();

    for (auto _ : state) {
        state.PauseTiming();
        auto sessionId = drmBenchmark->openSession();
        if (sessionId.size() == 0) {
            state.SkipWithError("Failed to open session");
            return;
        }

        KeyRequest result;
        auto ret = drmBenchmark->getDrmPlugin()->getKeyRequest(sessionId, content.initData, content.mimeType,
                                            KeyType::STREAMING, drmBenchmark->toAidlKeyedVector(content.optionalParameters),
                                            &result);
        if (!ret.isOk()) {
            state.SkipWithError("Failed to getKeyRequest");
            drmBenchmark->closeSession(sessionId);
            break;
        }

        vector<uint8_t> keyRequest = result.request;
        vector<uint8_t> keyResponse =
            drmBenchmark->getVendorModule()->handleKeyRequest(keyRequest, content.serverUrl);

        state.ResumeTiming();

        KeySetId keySetIdResult;
        auto res = drmBenchmark->getDrmPlugin()->provideKeyResponse(sessionId, keyResponse, &keySetIdResult);
        if (!res.isOk()) {
            state.SkipWithError("Failed to provideKeyResponse");
            break;
        }

        state.PauseTiming();
        drmBenchmark->closeSession(sessionId);
        state.ResumeTiming();
    }
}
BENCHMARK(BM_ProvideKeyResponse)->Apply(settings);

static void BM_Decrypt(benchmark::State& state, Mode mode) {
    BenchmarkMetrics metrics(state);
    int msgSize = state.range(0);

    auto sessionId = drmBenchmark->openSession();
    if (sessionId.size() == 0) {
        state.SkipWithError("Failed to open session");
        return;
    }

    auto content = drmBenchmark->getContent();
    if (content.keys.empty()) {
        state.SkipWithError("No keys in content config");
        drmBenchmark->closeSession(sessionId);
        return;
    }

    KeyRequest result;
    drmBenchmark->getDrmPlugin()->getKeyRequest(sessionId, content.initData, content.mimeType,
                                        KeyType::STREAMING, drmBenchmark->toAidlKeyedVector(content.optionalParameters),
                                        &result);

    vector<uint8_t> keyResponse =
        drmBenchmark->getVendorModule()->handleKeyRequest(result.request, content.serverUrl);

    KeySetId keySetIdResult;
    drmBenchmark->getDrmPlugin()->provideKeyResponse(sessionId, keyResponse, &keySetIdResult);

    drmBenchmark->getCryptoPlugin()->setMediaDrmSession(sessionId);

    const auto& key = content.keys[0];
    vector<uint8_t> iv(AES_BLOCK_SIZE, 0);
    const Pattern noPattern = {0, 0};

    const vector<SubSample> subSamples = {
            {.numBytesOfClearData = 0, .numBytesOfEncryptedData = static_cast<int32_t>(msgSize)}};

    SharedBuffer sourceBuffer;
    drmBenchmark->getDecryptMemory(msgSize * 2, 0, sourceBuffer);

    DecryptArgs args;
    args.secure = key.isSecure;
    args.keyId = key.keyId;
    args.iv = iv;
    args.mode = mode;
    args.pattern = noPattern;
    args.subSamples = subSamples;

    SharedBuffer sourceRange;
    sourceRange.bufferId = 0;
    sourceRange.offset = 0;
    sourceRange.size = msgSize;

    SharedBuffer destRange;
    destRange.bufferId = 0;
    destRange.offset = msgSize;
    destRange.size = msgSize;

    args.source = std::move(sourceRange);
    args.offset = 0;
    args.destination = std::move(destRange);

    for (auto _ : state) {
        int32_t bytesWritten = 0;
        auto res = drmBenchmark->getCryptoPlugin()->decrypt(args, &bytesWritten);
        if (!res.isOk()) {
             state.SkipWithError("Failed to decrypt");
             break;
        }
    }
    drmBenchmark->closeSession(sessionId);
}

static void BM_Decrypt_CTR(benchmark::State& state) {
    BM_Decrypt(state, Mode::AES_CTR);
}

static void BM_Decrypt_CBC(benchmark::State& state) {
    BM_Decrypt(state, Mode::AES_CBC);
}

BENCHMARK(BM_Decrypt_CTR)->Args({SMALL_MESSAGE_SIZE})->Apply(settings);
BENCHMARK(BM_Decrypt_CTR)->Args({MEDIUM_MESSAGE_SIZE})->Apply(settings);
BENCHMARK(BM_Decrypt_CTR)->Args({LARGE_MESSAGE_SIZE})->Apply(settings);
BENCHMARK(BM_Decrypt_CBC)->Args({SMALL_MESSAGE_SIZE})->Apply(settings);
BENCHMARK(BM_Decrypt_CBC)->Args({MEDIUM_MESSAGE_SIZE})->Apply(settings);
BENCHMARK(BM_Decrypt_CBC)->Args({LARGE_MESSAGE_SIZE})->Apply(settings);

namespace {

std::pair<std::string, SecurityLevel> ParseCommandLineFlags(int argc, char** argv) {
    std::string service_name = "widevine";
#if defined(COMPILE_SECURITY_LEVEL_L3)
    SecurityLevel sec_level = SecurityLevel::SW_SECURE_CRYPTO;
#elif defined(COMPILE_SECURITY_LEVEL_L1)
    SecurityLevel sec_level = SecurityLevel::HW_SECURE_ALL;
#else
    SecurityLevel sec_level = SecurityLevel::DEFAULT;
#endif

    // Add "security_level" / 'l' to the options
    static struct option long_options[] = {
        {"service_name", required_argument, 0, 's'},
        {"security_level", required_argument, 0, 'l'},
        {0, 0, 0, 0}
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "s:l:", long_options, nullptr)) != -1) {
        if (opt == 's') {
            service_name = optarg;
        } else if (opt == 'l') {
            std::string level_str = optarg;
            if (level_str == "L3") {
                sec_level = SecurityLevel::SW_SECURE_CRYPTO;
            } else if (level_str == "L1") {
                sec_level = SecurityLevel::HW_SECURE_ALL;
            } else {
                sec_level = SecurityLevel::DEFAULT;
            }
        }
    }
    return {service_name, sec_level};
}

}  // namespace

int main(int argc, char** argv) {
    ::benchmark::Initialize(&argc, argv);

    auto flags = ParseCommandLineFlags(argc, argv);
    std::string service_name = flags.first;
    SecurityLevel sec_level = flags.second;

    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    drmBenchmark = DrmBenchmarkWrapper::newInstance(service_name);
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        std::cerr << "Failed to initialize benchmark wrapper" << std::endl;
        return 1;
    }

    drmBenchmark->setSecurityLevel(sec_level);

    ::benchmark::RunSpecifiedBenchmarks();
}