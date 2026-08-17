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

#include <unistd.h>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <benchmark/benchmark.h>

#define LOG_TAG "DrmBenchmark"
#include <log/log.h>

#include "drm_hal_benchmark_utils.h"

std::unique_ptr<DrmHalVTSVendorModule_V1::ContentConfiguration> gContentConfig;
std::unique_ptr<DrmBenchmarkWrapper> gDrmBenchmark;

static void settings(benchmark::internal::Benchmark* benchmark) {
    benchmark->Unit(benchmark::kMillisecond);
}

static bool WaitForServiceShutdown(benchmark::State& state, const char* drmInstance) {
    // Wait for HAL to shut down.
    // HALs typically have a 5-second delay after the last
    // client disconnects before they exit. We wait slightly longer to be safe.
    sleep(6);

    // Verify the service is dead without waking it up.
    // AServiceManager_checkService returns nullptr if the service is stopped.
    ndk::SpAIBinder existingBinder(AServiceManager_checkService(drmInstance));
    if (existingBinder.get() != nullptr) {
        existingBinder = nullptr;
        state.SkipWithError(
                "Service is still running. Another process is holding a binder reference.");
        return false;
    }
    return true;
}

static auto WakeUpAndCreatePlugin(benchmark::State& state, const char* drmInstance) {
    std::shared_ptr<IDrmFactory> drmFactory;
    std::shared_ptr<IDrmPlugin> plugin;

    // waitForService will wake up the service.
    drmFactory =
            IDrmFactory::fromBinder(::ndk::SpAIBinder(AServiceManager_waitForService(drmInstance)));

    if (!drmFactory) {
        state.SkipWithError("Failed to wake up HAL");
        return std::make_pair(drmFactory, plugin);
    }

    std::array<uint8_t, 16> wv_uuid_bytes = {0xed, 0xef, 0x8b, 0xa9, 0x79, 0xd6, 0x4a, 0xce,
                                             0xa3, 0xc8, 0x27, 0xdc, 0xd5, 0x1d, 0x21, 0xed};
    Uuid widevine_uuid{wv_uuid_bytes};
    auto ret = drmFactory->createDrmPlugin(widevine_uuid,
                                           "aidl.android.hardware.drm.cold_benchmark", &plugin);
    if (!ret.isOk() || !plugin) {
        state.SkipWithError("Failed to create plugin");
        return std::make_pair(drmFactory, plugin);
    }
    return std::make_pair(drmFactory, plugin);
}

static void BM_ColdStart_GetKeyRequest(benchmark::State& state, SecurityLevel sec_level) {
    const char* drmInstance = "android.hardware.drm.IDrmFactory/widevine";
    if (!gContentConfig) {
        state.SkipWithError("Global content configuration is null");
        return;
    }

    std::vector<double> latencies_us;
    latencies_us.reserve(state.max_iterations);

    for (auto _ : state) {
        if (!WaitForServiceShutdown(state, drmInstance)) {
            return;
        }

        // Use a scope block so all smart pointers are destroyed when expected.
        {
            auto [drmFactory, plugin] = WakeUpAndCreatePlugin(state, drmInstance);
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

            if (!ret.isOk()) {
                state.SkipWithError("Failed to getKeyRequest");
                break;
            }
            plugin->closeSession(sessionId);
            std::chrono::duration<double, std::micro> elapsed_us = end - start;
            latencies_us.push_back(elapsed_us.count());

            std::chrono::duration<double> elapsed = end - start;
            state.SetIterationTime(elapsed.count());
        }
    }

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

static void BM_ColdStart_WaitForService(benchmark::State& state) {
    const char* drmInstance = "android.hardware.drm.IDrmFactory/widevine";

    std::vector<double> latencies_us;
    latencies_us.reserve(state.max_iterations);

    for (auto _ : state) {
        if (!WaitForServiceShutdown(state, drmInstance)) {
            return;
        }

        auto start = std::chrono::high_resolution_clock::now();
        ::ndk::SpAIBinder binder(AServiceManager_waitForService(drmInstance));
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

    ReportLatencyStats(state, latencies_us);
}

BENCHMARK(BM_ColdStart_WaitForService)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(50)
        ->UseManualTime();

static void BM_ColdStart_OpenSession(benchmark::State& state, SecurityLevel sec_level) {
    const char* drmInstance = "android.hardware.drm.IDrmFactory/widevine";

    std::vector<double> latencies_us;
    latencies_us.reserve(state.max_iterations);

    for (auto _ : state) {
        if (!WaitForServiceShutdown(state, drmInstance)) {
            return;
        }

        // Wake up factory and create plugin but don't time them.
        auto [drmFactory, plugin] = WakeUpAndCreatePlugin(state, drmInstance);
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

static void BM_Decrypt_30fps_33msDelay_CENC(benchmark::State& state, SecurityLevel sec_level) {
    const Pattern noPattern = {0, 0};
    PerformDelayedDecryptWorkload(state, Mode::AES_CTR, noPattern, 33333, sec_level,
                                   gDrmBenchmark.get());
}

static void BM_Decrypt_30fps_33msDelay_CBCS(benchmark::State& state, SecurityLevel sec_level) {
    const Pattern cbcsPattern = {.encryptBlocks = 1, .skipBlocks = 9};
    PerformDelayedDecryptWorkload(state, Mode::AES_CBC, cbcsPattern, 33333, sec_level,
                                  gDrmBenchmark.get());
}

static void BM_Decrypt_60fps_16msDelay_CENC(benchmark::State& state, SecurityLevel sec_level) {
    const Pattern noPattern = {0, 0};
    PerformDelayedDecryptWorkload(state, Mode::AES_CTR, noPattern, 16667, sec_level,
                                  gDrmBenchmark.get());
}

static void BM_Decrypt_60fps_16msDelay_CBCS(benchmark::State& state, SecurityLevel sec_level) {
    const Pattern cbcsPattern = {.encryptBlocks = 1, .skipBlocks = 9};
    PerformDelayedDecryptWorkload(state, Mode::AES_CBC, cbcsPattern, 16667, sec_level,
                                  gDrmBenchmark.get());
}

BENCHMARK_CAPTURE(BM_Decrypt_30fps_33msDelay_CENC, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->Iterations(1800)
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_Decrypt_30fps_33msDelay_CENC, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->Iterations(1800)
        ->UseManualTime()
        ->Apply(settings);

BENCHMARK_CAPTURE(BM_Decrypt_30fps_33msDelay_CBCS, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->Iterations(1800)
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_Decrypt_30fps_33msDelay_CBCS, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->Iterations(1800)
        ->UseManualTime()
        ->Apply(settings);

BENCHMARK_CAPTURE(BM_Decrypt_60fps_16msDelay_CENC, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->Iterations(1800)
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_Decrypt_60fps_16msDelay_CENC, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->Iterations(1800)
        ->UseManualTime()
        ->Apply(settings);

BENCHMARK_CAPTURE(BM_Decrypt_60fps_16msDelay_CBCS, L1, SecurityLevel::HW_SECURE_ALL)
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->Iterations(1800)
        ->UseManualTime()
        ->Apply(settings);
BENCHMARK_CAPTURE(BM_Decrypt_60fps_16msDelay_CBCS, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Args({SD_480P_MESSAGE_SIZE})
        ->Args({HD_720P_MESSAGE_SIZE})
        ->Args({FHD_1080P_MESSAGE_SIZE})
        ->Args({UHD_4K_MESSAGE_SIZE})
        ->Iterations(1800)
        ->UseManualTime()
        ->Apply(settings);

int main(int argc, char** argv) {
    ::benchmark::Initialize(&argc, argv);
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    gDrmBenchmark.reset(DrmBenchmarkWrapper::newInstance(
            "widevine", "aidl.android.hardware.drm.cold_benchmark"));

    // Provision if needed outside the benchmark loop.
    {
        ALOGD("Starting setup provisioning...");
        DrmBenchmarkWrapper* provisioner = DrmBenchmarkWrapper::newInstance(
                "widevine", "aidl.android.hardware.drm.cold_benchmark");
        if (provisioner) {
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
            delete provisioner;  // Drop reference so lazy HAL can shut down.
        } else {
            ALOGD("Failed to create provisioner (module not found?)");
        }
    }

    ::benchmark::RunSpecifiedBenchmarks();
}