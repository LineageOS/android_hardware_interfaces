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

#include <iostream>

#include <android/binder_process.h>
#include <log/log.h>
#include <openssl/aes.h>

#include <benchmark/benchmark.h>

#include <aidl/android/hardware/drm/DecryptArgs.h>
#include <aidl/android/hardware/drm/DestinationBuffer.h>
#include <aidl/android/hardware/drm/ICryptoPlugin.h>
#include <aidl/android/hardware/drm/IDrmPlugin.h>
#include <aidl/android/hardware/drm/KeyRequest.h>
#include <aidl/android/hardware/drm/KeyRequestType.h>
#include <aidl/android/hardware/drm/KeySetId.h>
#include <aidl/android/hardware/drm/KeyType.h>
#include <aidl/android/hardware/drm/Mode.h>
#include <aidl/android/hardware/drm/Pattern.h>
#include <aidl/android/hardware/drm/SecurityLevel.h>
#include <aidl/android/hardware/drm/SharedBuffer.h>
#include <aidl/android/hardware/drm/Status.h>
#include <aidl/android/hardware/drm/SubSample.h>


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

#include "drm_hal_benchmark_utils.h"

unique_ptr<DrmBenchmarkWrapper> drmBenchmark;

static void settings(benchmark::internal::Benchmark* benchmark) {
    benchmark->Unit(benchmark::kMillisecond);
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
            drmBenchmark->closeSession(sessionId);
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
            drmBenchmark->closeSession(sessionId);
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
    auto ret = drmBenchmark->getDrmPlugin()->getKeyRequest(sessionId, content.initData, content.mimeType,
                                        KeyType::STREAMING, drmBenchmark->toAidlKeyedVector(content.optionalParameters),
                                        &result);
    if (!ret.isOk()) {
        state.SkipWithError("Failed to getKeyRequest");
        drmBenchmark->closeSession(sessionId);
        return;
    }

    vector<uint8_t> keyResponse =
        drmBenchmark->getVendorModule()->handleKeyRequest(result.request, content.serverUrl);

    KeySetId keySetIdResult;
    auto res = drmBenchmark->getDrmPlugin()->provideKeyResponse(sessionId, keyResponse, &keySetIdResult);
    if (!res.isOk()) {
        state.SkipWithError("Failed to provideKeyResponse");
        drmBenchmark->closeSession(sessionId);
        return;
    }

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
// TODO(b/490191438) Consider removing conditional compilation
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

    drmBenchmark.reset(DrmBenchmarkWrapper::newInstance(service_name, "aidl.android.hardware.drm.benchmark"));
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        std::cerr << "Failed to initialize benchmark wrapper" << std::endl;
        return 1;
    }

    drmBenchmark->setSecurityLevel(sec_level);

    ::benchmark::RunSpecifiedBenchmarks();
}