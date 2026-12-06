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

#define LOG_TAG "drm_wv_hal_benchmark"

#include <getopt.h>
#include <chrono>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <aidl/android/hardware/drm/Mode.h>
#include <aidl/android/hardware/drm/Pattern.h>
#include <aidl/android/hardware/drm/SecurityLevel.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <benchmark/benchmark.h>
#include <log/log.h>

#include "drm_hal_benchmark_utils.h"

using namespace aidl::android::hardware::drm;
using namespace std;

namespace {

std::string gServiceName = "widevine";
std::unique_ptr<DrmBenchmarkWrapper> drmBenchmark;

static DrmBenchmarkWrapper* GetDrmBenchmark() {
    if (!drmBenchmark) {
        drmBenchmark = DrmBenchmarkWrapper::newInstance(gServiceName,
                                                        "aidl.android.hardware.drm.microbenchmark");
    }
    return drmBenchmark.get();
}

static void settings(benchmark::internal::Benchmark* benchmark) {
    benchmark->Unit(benchmark::kMillisecond);
}

struct BenchmarkMetrics {
    benchmark::State& state_;

    // Runs at the START of the test
    explicit BenchmarkMetrics(benchmark::State& state) : state_(state) {
        auto* benchmark = GetDrmBenchmark();
        if (benchmark && benchmark->isValid()) {
            state_.SetLabel("hal:" + benchmark->getServiceName());
        }
    }

    ~BenchmarkMetrics() { state_.counters["Total_Iterations"] = state_.iterations(); }
};

static void BM_OpenCloseSession(benchmark::State& state, SecurityLevel sec_level) {
    auto* drmBenchmark = GetDrmBenchmark();
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("Failed to initialize benchmark wrapper");
        return;
    }
    drmBenchmark->setSecurityLevel(sec_level);
    BenchmarkMetrics metrics(state);
    for (auto _ : state) {
        auto start = std::chrono::high_resolution_clock::now();
        auto sessionId = drmBenchmark->openSession();
        if (sessionId.empty()) {
            state.SkipWithError("Failed to open session");
            return;
        }
        drmBenchmark->closeSession(sessionId);
        auto end = std::chrono::high_resolution_clock::now();
        std::chrono::duration<double> elapsed = end - start;
        state.SetIterationTime(elapsed.count());
    }
}
BENCHMARK_CAPTURE(BM_OpenCloseSession, L1, SecurityLevel::HW_SECURE_ALL)
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_OpenCloseSession, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->UseManualTime()
        ->Apply(settings);

static void BM_GetKeyRequest(benchmark::State& state, SecurityLevel sec_level) {
    auto* drmBenchmark = GetDrmBenchmark();
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("Failed to initialize benchmark wrapper");
        return;
    }
    drmBenchmark->setSecurityLevel(sec_level);
    BenchmarkMetrics metrics(state);
    auto content = drmBenchmark->getContent();

    for (auto _ : state) {
        auto sessionId = drmBenchmark->openSession();
        if (sessionId.size() == 0) {
            state.SkipWithError("Failed to open session");
            return;
        }

        KeyRequest result;
        auto start = std::chrono::high_resolution_clock::now();
        auto ret = drmBenchmark->getDrmPlugin()->getKeyRequest(
                sessionId, content.initData, content.mimeType, KeyType::STREAMING,
                drmBenchmark->toAidlKeyedVector(content.optionalParameters), &result);
        auto end = std::chrono::high_resolution_clock::now();
        if (!ret.isOk()) {
            state.SkipWithError("Failed to getKeyRequest");
            drmBenchmark->closeSession(sessionId);
            break;
        }

        drmBenchmark->closeSession(sessionId);
        std::chrono::duration<double> elapsed = end - start;
        state.SetIterationTime(elapsed.count());
    }
}
BENCHMARK_CAPTURE(BM_GetKeyRequest, L1, SecurityLevel::HW_SECURE_ALL)
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_GetKeyRequest, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->UseManualTime()
        ->Apply(settings);

static void BM_ProvideKeyResponse(benchmark::State& state, SecurityLevel sec_level) {
    auto* drmBenchmark = GetDrmBenchmark();
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("Failed to initialize benchmark wrapper");
        return;
    }
    drmBenchmark->setSecurityLevel(sec_level);
    BenchmarkMetrics metrics(state);
    auto content = drmBenchmark->getContent();

    for (auto _ : state) {
        auto sessionId = drmBenchmark->openSession();
        if (sessionId.size() == 0) {
            state.SkipWithError("Failed to open session");
            return;
        }

        KeyRequest result;
        auto ret = drmBenchmark->getDrmPlugin()->getKeyRequest(
                sessionId, content.initData, content.mimeType, KeyType::STREAMING,
                drmBenchmark->toAidlKeyedVector(content.optionalParameters), &result);
        if (!ret.isOk()) {
            state.SkipWithError("Failed to getKeyRequest");
            drmBenchmark->closeSession(sessionId);
            break;
        }

        vector<uint8_t> keyRequest = result.request;
        vector<uint8_t> keyResponse =
                drmBenchmark->getVendorModule()->handleKeyRequest(keyRequest, content.serverUrl);

        KeySetId keySetIdResult;
        auto start = std::chrono::high_resolution_clock::now();
        auto res = drmBenchmark->getDrmPlugin()->provideKeyResponse(sessionId, keyResponse,
                                                                    &keySetIdResult);
        auto end = std::chrono::high_resolution_clock::now();
        if (!res.isOk()) {
            state.SkipWithError("Failed to provideKeyResponse");
            drmBenchmark->closeSession(sessionId);
            break;
        }

        drmBenchmark->closeSession(sessionId);
        std::chrono::duration<double> elapsed = end - start;
        state.SetIterationTime(elapsed.count());
    }
}
BENCHMARK_CAPTURE(BM_ProvideKeyResponse, L1, SecurityLevel::HW_SECURE_ALL)
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_ProvideKeyResponse, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->UseManualTime()
        ->Apply(settings);

static void BM_Decrypt_CENC(benchmark::State& state, SecurityLevel sec_level) {
    auto* drmBenchmark = GetDrmBenchmark();
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("Failed to initialize benchmark wrapper");
        return;
    }
    const Pattern noPattern = {0, 0};
    PerformDecryptWorkload(state, Mode::AES_CTR, noPattern, sec_level, drmBenchmark);
}

static void BM_Decrypt_CBCS(benchmark::State& state, SecurityLevel sec_level) {
    auto* drmBenchmark = GetDrmBenchmark();
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("Failed to initialize benchmark wrapper");
        return;
    }
    const Pattern cbcsPattern = {.encryptBlocks = 1, .skipBlocks = 9};
    PerformDecryptWorkload(state, Mode::AES_CBC, cbcsPattern, sec_level, drmBenchmark);
}

BENCHMARK_CAPTURE(BM_Decrypt_CENC, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({kSmallMessageSize})
        ->Args({kMediumMessageSize})
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_Decrypt_CENC, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({kSmallMessageSize})
        ->Args({kMediumMessageSize})
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->UseManualTime()
        ->Apply(settings);

BENCHMARK_CAPTURE(BM_Decrypt_CBCS, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({kSmallMessageSize})
        ->Args({kMediumMessageSize})
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_Decrypt_CBCS, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({kSmallMessageSize})
        ->Args({kMediumMessageSize})
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->UseManualTime()
        ->Apply(settings);

std::string ParseCommandLineFlags(int argc, char** argv) {
    std::string service_name = "widevine";
    static struct option long_options[] = {{"service_name", required_argument, 0, 's'},
                                           {0, 0, 0, 0}};

    int opt;
    while ((opt = getopt_long(argc, argv, "s:", long_options, nullptr)) != -1) {
        if (opt == 's') {
            service_name = optarg;
        }
    }
    return service_name;
}

static void ProvisionIfNeeded() {
    auto* benchmark = GetDrmBenchmark();
    if (benchmark && benchmark->isValid()) {
        benchmark->setSecurityLevel(SecurityLevel::HW_SECURE_ALL);
        auto sessionL1 = benchmark->openSession();
        if (!sessionL1.empty()) {
            benchmark->closeSession(sessionL1);
        }

        benchmark->setSecurityLevel(SecurityLevel::SW_SECURE_CRYPTO);
        auto sessionL3 = benchmark->openSession();
        if (!sessionL3.empty()) {
            benchmark->closeSession(sessionL3);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    ::benchmark::Initialize(&argc, argv);

    gServiceName = ParseCommandLineFlags(argc, argv);

    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    ProvisionIfNeeded();

    ::benchmark::RunSpecifiedBenchmarks();
    return 0;
}