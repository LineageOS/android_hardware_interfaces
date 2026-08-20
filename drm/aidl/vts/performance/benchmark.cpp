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

#include <aidl/android/hardware/drm/Mode.h>
#include <aidl/android/hardware/drm/Pattern.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <benchmark/benchmark.h>
#include <getopt.h>
#include <log/log.h>
#include <iostream>
#include <utility>

#include "drm_hal_benchmark_utils.h"

using namespace aidl::android::hardware::drm;
using namespace std;

namespace {

std::unique_ptr<DrmBenchmarkWrapper> drmBenchmark;

static void settings(benchmark::internal::Benchmark* benchmark) {
    benchmark->Unit(benchmark::kMillisecond);
}

struct BenchmarkMetrics {
    benchmark::State& state_;

    // Runs at the START of the test
    BenchmarkMetrics(benchmark::State& state) : state_(state) {
        state_.SetLabel("hal:" + drmBenchmark->getServiceName());
    }

    ~BenchmarkMetrics() { state_.counters["Total_Iterations"] = state_.iterations(); }
};

static void BM_OpenCloseSession(benchmark::State& state, SecurityLevel sec_level) {
    drmBenchmark->setSecurityLevel(sec_level);
    BenchmarkMetrics metrics(state);
    for (auto _ : state) {
        auto start = std::chrono::high_resolution_clock::now();
        auto sessionId = drmBenchmark->openSession();
        if (sessionId.size() == 0) {
            state.SkipWithError("Failed to open session");
            return;
        }
        drmBenchmark->closeSession(sessionId);
        auto end = std::chrono::high_resolution_clock::now();
        std::chrono::duration<double> elapsed = end - start;
        state.SetIterationTime(elapsed.count());
    }
}
BENCHMARK_CAPTURE(BM_OpenCloseSession, L1, SecurityLevel::HW_SECURE_ALL)->UseManualTime();
BENCHMARK_CAPTURE(BM_OpenCloseSession, L3, SecurityLevel::SW_SECURE_CRYPTO)->UseManualTime();

static void BM_GetKeyRequest(benchmark::State& state, SecurityLevel sec_level) {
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
BENCHMARK_CAPTURE(BM_GetKeyRequest, L1, SecurityLevel::HW_SECURE_ALL)->UseManualTime();
BENCHMARK_CAPTURE(BM_GetKeyRequest, L3, SecurityLevel::SW_SECURE_CRYPTO)->UseManualTime();

static void BM_ProvideKeyResponse(benchmark::State& state, SecurityLevel sec_level) {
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
    const Pattern noPattern = {0, 0};
    PerformDecryptWorkload(state, Mode::AES_CTR, noPattern, sec_level, drmBenchmark.get());
}

static void BM_Decrypt_CBCS(benchmark::State& state, SecurityLevel sec_level) {
    const Pattern cbcsPattern = {.encryptBlocks = 1, .skipBlocks = 9};
    PerformDecryptWorkload(state, Mode::AES_CBC, cbcsPattern, sec_level, drmBenchmark.get());
}

BENCHMARK_CAPTURE(BM_Decrypt_CENC, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({SMALL_MESSAGE_SIZE})
        ->Args({MEDIUM_MESSAGE_SIZE})
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_Decrypt_CENC, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({SMALL_MESSAGE_SIZE})
        ->Args({MEDIUM_MESSAGE_SIZE})
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->UseManualTime()
        ->Apply(settings);

BENCHMARK_CAPTURE(BM_Decrypt_CBCS, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({SMALL_MESSAGE_SIZE})
        ->Args({MEDIUM_MESSAGE_SIZE})
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_Decrypt_CBCS, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({SMALL_MESSAGE_SIZE})
        ->Args({MEDIUM_MESSAGE_SIZE})
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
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

}  // namespace

int main(int argc, char** argv) {
    ::benchmark::Initialize(&argc, argv);

    std::string service_name = ParseCommandLineFlags(argc, argv);

    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    drmBenchmark.reset(
            DrmBenchmarkWrapper::newInstance(service_name, "aidl.android.hardware.drm.benchmark"));
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        std::cerr << "Failed to initialize benchmark wrapper" << std::endl;
        return 1;
    }

    ::benchmark::RunSpecifiedBenchmarks();
}