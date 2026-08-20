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

#include <getopt.h>
#include <unistd.h>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <benchmark/benchmark.h>

#define LOG_TAG "DrmBenchmark"
#include <log/log.h>

#include "drm_hal_benchmark_utils.h"

using namespace aidl::android::hardware::drm;
using namespace std;

namespace {

std::string gServiceName = "widevine";
std::unique_ptr<DrmHalVTSVendorModule_V1::ContentConfiguration> gContentConfig;
std::unique_ptr<DrmBenchmarkWrapper> gDrmBenchmark;

std::string GetDrmInstance() {
    return HalFullName(IDrmFactory::descriptor, gServiceName);
}

bool WaitForServiceShutdown(benchmark::State& state, const char* drmInstance) {
    // Wait for HAL to shut down. AidlLazyServiceRegistrar checks for idle clients
    // on a periodic ~5-second timerfd loop in servicemanager.
    sleep(5);

    constexpr int kMaxRetries = 10;
    constexpr int kPollIntervalMs = 400;
    for (int i = 0; i < kMaxRetries; ++i) {
        ndk::SpAIBinder existingBinder(AServiceManager_checkService(drmInstance));
        if (existingBinder.get() == nullptr) {
            return true;
        }
        existingBinder = nullptr;
        usleep(kPollIntervalMs * 1000);
    }

    state.SkipWithMessage(
            "HAL is not lazy or service is still running (another process holding binder ref)");
    return false;
}

std::pair<std::shared_ptr<IDrmFactory>, std::shared_ptr<IDrmPlugin>> WakeUpAndCreatePlugin(
        benchmark::State& state, const char* drmInstance) {
    std::shared_ptr<IDrmFactory> drmFactory;
    std::shared_ptr<IDrmPlugin> plugin;

    // waitForService will wake up the service.
    drmFactory =
            IDrmFactory::fromBinder(::ndk::SpAIBinder(AServiceManager_waitForService(drmInstance)));

    if (!drmFactory) {
        state.SkipWithError("Failed to wake up HAL");
        return std::make_pair(drmFactory, plugin);
    }

    Uuid widevineUuid{kWidevineUuidBytes};
    auto ret = drmFactory->createDrmPlugin(widevineUuid,
                                           "aidl.android.hardware.drm.local_benchmark", &plugin);
    if (!ret.isOk() || !plugin) {
        state.SkipWithError("Failed to create plugin");
        return std::make_pair(drmFactory, plugin);
    }
    return std::make_pair(drmFactory, plugin);
}

void BM_ColdStart_GetKeyRequest(benchmark::State& state, SecurityLevel sec_level) {
    const std::string drmInstance = GetDrmInstance();
    if (!gContentConfig) {
        state.SkipWithError("Global content configuration is null");
        return;
    }

    std::vector<double> latencies_us;
    latencies_us.reserve(state.max_iterations);

    for (auto _ : state) {
        if (!WaitForServiceShutdown(state, drmInstance.c_str())) {
            return;
        }

        // Use a scope block so all smart pointers are destroyed when expected.
        {
            auto [drmFactory, plugin] = WakeUpAndCreatePlugin(state, drmInstance.c_str());
            if (!plugin) {
                return;
            }

            std::vector<uint8_t> sessionId;
            auto open_res = plugin->openSession(sec_level, &sessionId);
            if (!open_res.isOk() || sessionId.empty()) {
                std::string error_msg = "Failed to open session: " + open_res.getDescription();
                state.SkipWithError(error_msg.c_str());
                return;
            }

            // The first key request triggers the heavy initialization cost of the HAL.
            KeyRequest result;
            auto start = std::chrono::high_resolution_clock::now();
            auto ret = plugin->getKeyRequest(
                    sessionId, gContentConfig->initData, gContentConfig->mimeType,
                    KeyType::STREAMING,
                    DrmBenchmarkWrapper::toAidlKeyedVector(gContentConfig->optionalParameters),
                    &result);
            auto end = std::chrono::high_resolution_clock::now();

            plugin->closeSession(sessionId);

            if (!ret.isOk()) {
                state.SkipWithError("Failed to getKeyRequest");
                break;
            }
            std::chrono::duration<double, std::micro> elapsed_us = end - start;
            latencies_us.push_back(elapsed_us.count());

            std::chrono::duration<double> elapsed = end - start;
            state.SetIterationTime(elapsed.count());
        }
    }

    state.SetLabel("hal:" + gServiceName);
    state.counters["Total_Iterations"] = state.iterations();
    ReportLatencyStats(state, latencies_us);
}

BENCHMARK_CAPTURE(BM_ColdStart_GetKeyRequest, L1, SecurityLevel::HW_SECURE_ALL)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(50)
        ->UseManualTime();
BENCHMARK_CAPTURE(BM_ColdStart_GetKeyRequest, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(50)
        ->UseManualTime();

void BM_ColdStart_WaitForService(benchmark::State& state) {
    const std::string drmInstance = GetDrmInstance();

    std::vector<double> latencies_us;
    latencies_us.reserve(state.max_iterations);

    for (auto _ : state) {
        if (!WaitForServiceShutdown(state, drmInstance.c_str())) {
            return;
        }

        auto start = std::chrono::high_resolution_clock::now();
        ::ndk::SpAIBinder binder(AServiceManager_waitForService(drmInstance.c_str()));
        auto end = std::chrono::high_resolution_clock::now();

        if (binder.get() == nullptr) {
            state.SkipWithError("Failed to wait for service");
            return;
        }
        std::chrono::duration<double, std::micro> elapsed_us = end - start;
        latencies_us.push_back(elapsed_us.count());

        std::chrono::duration<double> elapsed = end - start;
        state.SetIterationTime(elapsed.count());
    }

    state.SetLabel("hal:" + gServiceName);
    state.counters["Total_Iterations"] = state.iterations();
    ReportLatencyStats(state, latencies_us);
}

BENCHMARK(BM_ColdStart_WaitForService)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(50)
        ->UseManualTime();

void BM_ColdStart_OpenSession(benchmark::State& state, SecurityLevel sec_level) {
    const std::string drmInstance = GetDrmInstance();

    std::vector<double> latencies_us;
    latencies_us.reserve(state.max_iterations);

    for (auto _ : state) {
        if (!WaitForServiceShutdown(state, drmInstance.c_str())) {
            return;
        }

        // Wake up factory and create plugin but don't time them.
        auto [drmFactory, plugin] = WakeUpAndCreatePlugin(state, drmInstance.c_str());
        if (!plugin) {
            return;
        }

        std::vector<uint8_t> sessionId;

        auto start = std::chrono::high_resolution_clock::now();
        auto open_res = plugin->openSession(sec_level, &sessionId);
        auto end = std::chrono::high_resolution_clock::now();

        if (!open_res.isOk() || sessionId.empty()) {
            std::string error_msg = "Failed to open session: " + open_res.getDescription();
            state.SkipWithError(error_msg.c_str());
            return;
        }

        plugin->closeSession(sessionId);
        std::chrono::duration<double, std::micro> elapsed_us = end - start;
        latencies_us.push_back(elapsed_us.count());

        std::chrono::duration<double> elapsed = end - start;
        state.SetIterationTime(elapsed.count());
    }

    state.SetLabel("hal:" + gServiceName);
    state.counters["Total_Iterations"] = state.iterations();
    ReportLatencyStats(state, latencies_us);
}

BENCHMARK_CAPTURE(BM_ColdStart_OpenSession, L1, SecurityLevel::HW_SECURE_ALL)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(50)
        ->UseManualTime();
BENCHMARK_CAPTURE(BM_ColdStart_OpenSession, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(50)
        ->UseManualTime();

DrmBenchmarkWrapper* GetDrmBenchmark() {
    if (!gDrmBenchmark) {
        gDrmBenchmark = DrmBenchmarkWrapper::newInstance(
                gServiceName, "aidl.android.hardware.drm.local_benchmark");
    }
    return gDrmBenchmark.get();
}

static void BM_Decrypt_30fps_33msDelay_CENC(benchmark::State& state, SecurityLevel sec_level) {
    auto* drmBenchmark = GetDrmBenchmark();
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("Failed to initialize DRM benchmark wrapper");
        return;
    }
    const Pattern noPattern = {0, 0};
    PerformDelayedDecryptWorkload(state, Mode::AES_CTR, noPattern, 33333, sec_level, drmBenchmark);
}

static void BM_Decrypt_30fps_33msDelay_CBCS(benchmark::State& state, SecurityLevel sec_level) {
    auto* drmBenchmark = GetDrmBenchmark();
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("Failed to initialize DRM benchmark wrapper");
        return;
    }
    const Pattern cbcsPattern = {.encryptBlocks = 1, .skipBlocks = 9};
    PerformDelayedDecryptWorkload(state, Mode::AES_CBC, cbcsPattern, 33333, sec_level,
                                  drmBenchmark);
}

static void BM_Decrypt_60fps_16msDelay_CENC(benchmark::State& state, SecurityLevel sec_level) {
    auto* drmBenchmark = GetDrmBenchmark();
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("Failed to initialize DRM benchmark wrapper");
        return;
    }
    const Pattern noPattern = {0, 0};
    PerformDelayedDecryptWorkload(state, Mode::AES_CTR, noPattern, 16667, sec_level, drmBenchmark);
}

static void BM_Decrypt_60fps_16msDelay_CBCS(benchmark::State& state, SecurityLevel sec_level) {
    auto* drmBenchmark = GetDrmBenchmark();
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("Failed to initialize DRM benchmark wrapper");
        return;
    }
    const Pattern cbcsPattern = {.encryptBlocks = 1, .skipBlocks = 9};
    PerformDelayedDecryptWorkload(state, Mode::AES_CBC, cbcsPattern, 16667, sec_level,
                                  drmBenchmark);
}

BENCHMARK_CAPTURE(BM_Decrypt_30fps_33msDelay_CENC, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->Unit(benchmark::kMillisecond)
        ->Iterations(1800)
        ->UseManualTime();
BENCHMARK_CAPTURE(BM_Decrypt_30fps_33msDelay_CENC, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->Unit(benchmark::kMillisecond)
        ->Iterations(1800)
        ->UseManualTime();

BENCHMARK_CAPTURE(BM_Decrypt_30fps_33msDelay_CBCS, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->Unit(benchmark::kMillisecond)
        ->Iterations(1800)
        ->UseManualTime();
BENCHMARK_CAPTURE(BM_Decrypt_30fps_33msDelay_CBCS, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->Unit(benchmark::kMillisecond)
        ->Iterations(1800)
        ->UseManualTime();

BENCHMARK_CAPTURE(BM_Decrypt_60fps_16msDelay_CENC, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->Unit(benchmark::kMillisecond)
        ->Iterations(1800)
        ->UseManualTime();
BENCHMARK_CAPTURE(BM_Decrypt_60fps_16msDelay_CENC, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->Unit(benchmark::kMillisecond)
        ->Iterations(1800)
        ->UseManualTime();

BENCHMARK_CAPTURE(BM_Decrypt_60fps_16msDelay_CBCS, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->Unit(benchmark::kMillisecond)
        ->Iterations(1800)
        ->UseManualTime();
BENCHMARK_CAPTURE(BM_Decrypt_60fps_16msDelay_CBCS, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({kSd480pMessageSize})
        ->Args({kHd720pMessageSize})
        ->Args({kFhd1080pMessageSize})
        ->Args({kUhd4kMessageSize})
        ->Unit(benchmark::kMillisecond)
        ->Iterations(1800)
        ->UseManualTime();

std::string ParseCommandLineFlags(int argc, char** argv) {
    std::string serviceName = "widevine";
    static struct option long_options[] = {{"service_name", required_argument, nullptr, 's'},
                                           {nullptr, 0, nullptr, 0}};

    optind = 1;
    int opt;
    while ((opt = getopt_long(argc, argv, "s:", long_options, nullptr)) != -1) {
        if (opt == 's') {
            serviceName = optarg;
        }
    }
    return serviceName;
}

}  // namespace

int main(int argc, char** argv) {
    ::benchmark::Initialize(&argc, argv);
    gServiceName = ParseCommandLineFlags(argc, argv);

    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    // Provision if needed outside the benchmark loop.
    {
        ALOGD("Starting setup provisioning...");
        std::unique_ptr<DrmBenchmarkWrapper> provisioner = DrmBenchmarkWrapper::newInstance(
                gServiceName, "aidl.android.hardware.drm.local_benchmark");
        if (provisioner && provisioner->isValid()) {
            ALOGD("Provisioner created successfully");

            provisioner->setSecurityLevel(SecurityLevel::HW_SECURE_ALL);
            auto sessionL1 = provisioner->openSession();
            if (!sessionL1.empty()) {
                ALOGD("L1 Session opened successfully in setup");
                provisioner->closeSession(sessionL1);
            } else {
                ALOGD("Failed to open L1 session in setup (provisioning might have failed)");
            }

            provisioner->setSecurityLevel(SecurityLevel::SW_SECURE_CRYPTO);
            auto sessionL3 = provisioner->openSession();
            if (!sessionL3.empty()) {
                ALOGD("L3 Session opened successfully in setup");
                provisioner->closeSession(sessionL3);
            } else {
                ALOGD("Failed to open L3 session in setup (provisioning might have failed)");
            }

            gContentConfig = std::make_unique<DrmHalVTSVendorModule_V1::ContentConfiguration>(
                    provisioner->getContent());
        } else {
            ALOGD("Failed to create provisioner (module not found?)");
        }
    }

    ::benchmark::RunSpecifiedBenchmarks();
    return 0;
}