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
#include <cstdlib>
#include <string>

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <benchmark/benchmark.h>

#define LOG_TAG "DrmBenchmark"
#include <log/log.h>

#include "drm_hal_benchmark_utils.h"

std::unique_ptr<DrmHalVTSVendorModule_V1::ContentConfiguration> gContentConfig;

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

    for (auto _ : state) {
        state.PauseTiming();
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
            // Resume timing to measure cold getKeyRequest.
            state.ResumeTiming();
            auto ret = plugin->getKeyRequest(
                    sessionId, gContentConfig->initData, gContentConfig->mimeType,
                    KeyType::STREAMING,
                    DrmBenchmarkWrapper::toAidlKeyedVector(gContentConfig->optionalParameters),
                    &result);

            if (!ret.isOk()) {
                state.SkipWithError("Failed to getKeyRequest");
                break;
            }
            state.PauseTiming();
            plugin->closeSession(sessionId);
        }
    }

    state.counters["Total_Iterations"] = state.iterations();
}

BENCHMARK_CAPTURE(BM_ColdStart_GetKeyRequest, L1, SecurityLevel::HW_SECURE_ALL)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(10);
BENCHMARK_CAPTURE(BM_ColdStart_GetKeyRequest, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(10);

static void BM_ColdStart_WaitForService(benchmark::State& state) {
    const char* drmInstance = "android.hardware.drm.IDrmFactory/widevine";

    for (auto _ : state) {
        state.PauseTiming();
        if (!WaitForServiceShutdown(state, drmInstance)) {
            return;
        }

        state.ResumeTiming();
        ::ndk::SpAIBinder binder(AServiceManager_waitForService(drmInstance));
        state.PauseTiming();

        if (binder.get() == nullptr) {
            state.SkipWithError("Failed to wait for service");
            return;
        }
    }

    state.counters["Total_Iterations"] = state.iterations();
}

BENCHMARK(BM_ColdStart_WaitForService)->Unit(benchmark::kMillisecond)->Iterations(10);

static void BM_ColdStart_OpenSession(benchmark::State& state, SecurityLevel sec_level) {
    const char* drmInstance = "android.hardware.drm.IDrmFactory/widevine";

    for (auto _ : state) {
        state.PauseTiming();
        if (!WaitForServiceShutdown(state, drmInstance)) {
            return;
        }

        // Wake up factory and create plugin but don't time them.
        auto [drmFactory, plugin] = WakeUpAndCreatePlugin(state, drmInstance);
        if (!plugin) {
            return;
        }

        std::vector<uint8_t> sessionId;

        state.ResumeTiming();
        auto open_res = plugin->openSession(sec_level, &sessionId);
        state.PauseTiming();

        if (!open_res.isOk() || sessionId.empty()) {
            std::string error_msg = "Failed to open session: " + open_res.getDescription();
            state.SkipWithError(error_msg.c_str());
            return;
        }

        plugin->closeSession(sessionId);
    }

    state.counters["Total_Iterations"] = state.iterations();
}

BENCHMARK_CAPTURE(BM_ColdStart_OpenSession, L1, SecurityLevel::HW_SECURE_ALL)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(10);
BENCHMARK_CAPTURE(BM_ColdStart_OpenSession, L3, SecurityLevel::SW_SECURE_CRYPTO)
        ->Unit(benchmark::kMillisecond)
        ->Iterations(10);

int main(int argc, char** argv) {
    ::benchmark::Initialize(&argc, argv);
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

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