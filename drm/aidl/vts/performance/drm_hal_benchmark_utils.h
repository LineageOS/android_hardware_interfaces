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

#pragma once

#include <unistd.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <benchmark/benchmark.h>

#include <aidl/android/hardware/drm/DecryptArgs.h>
#include <aidl/android/hardware/drm/ICryptoPlugin.h>
#include <aidl/android/hardware/drm/IDrmFactory.h>
#include <aidl/android/hardware/drm/IDrmPlugin.h>
#include <aidl/android/hardware/drm/KeyRequest.h>
#include <aidl/android/hardware/drm/KeyRequestType.h>
#include <aidl/android/hardware/drm/KeySetId.h>
#include <aidl/android/hardware/drm/KeyType.h>
#include <aidl/android/hardware/drm/KeyValue.h>
#include <aidl/android/hardware/drm/Mode.h>
#include <aidl/android/hardware/drm/Pattern.h>
#include <aidl/android/hardware/drm/SecurityLevel.h>
#include <aidl/android/hardware/drm/SharedBuffer.h>
#include <aidl/android/hardware/drm/SubSample.h>
#include <aidl/android/hardware/drm/Uuid.h>

#include "drm_hal_vendor_module_api.h"
#include "vendor_modules.h"

constexpr int kSmallMessageSize = 64;
constexpr int kMediumMessageSize = 1024;
constexpr int kSd480pMessageSize = 8192;
constexpr int kHd720pMessageSize = 16384;
constexpr int kFhd1080pMessageSize = 32768;
constexpr int kUhd4kMessageSize = 131072;
constexpr int kAesBlockSize = 16;

// Backward-compatible aliases
constexpr int SMALL_MESSAGE_SIZE = kSmallMessageSize;
constexpr int MEDIUM_MESSAGE_SIZE = kMediumMessageSize;
constexpr int SD_480P_MESSAGE_SIZE = kSd480pMessageSize;
constexpr int HD_720P_MESSAGE_SIZE = kHd720pMessageSize;
constexpr int FHD_1080P_MESSAGE_SIZE = kFhd1080pMessageSize;
constexpr int UHD_4K_MESSAGE_SIZE = kUhd4kMessageSize;
constexpr int AES_BLOCK_SIZE = kAesBlockSize;

constexpr std::array<uint8_t, 16> kWidevineUuidBytes = {0xed, 0xef, 0x8b, 0xa9, 0x79, 0xd6,
                                                        0x4a, 0xce, 0xa3, 0xc8, 0x27, 0xdc,
                                                        0xd5, 0x1d, 0x21, 0xed};

std::string HalBaseName(const std::string& fullname);
std::string HalFullName(const std::string& iface, const std::string& basename);

double StatisticsPercentile(const std::vector<double>& v, double p);
double StatisticsP50(const std::vector<double>& v);
double StatisticsP75(const std::vector<double>& v);
double StatisticsP95(const std::vector<double>& v);
double StatisticsP99(const std::vector<double>& v);
double StatisticsMin(const std::vector<double>& v);
double StatisticsMax(const std::vector<double>& v);
double StatisticsMean(const std::vector<double>& v);

void ReportLatencyStats(benchmark::State& state, const std::vector<double>& latencies_us);

class DrmBenchmarkWrapper {
  private:
    std::shared_ptr<aidl::android::hardware::drm::IDrmFactory> drmFactory_;
    std::shared_ptr<aidl::android::hardware::drm::IDrmPlugin> drmPlugin_;
    std::shared_ptr<aidl::android::hardware::drm::ICryptoPlugin> cryptoPlugin_;
    std::unique_ptr<drm_vts::VendorModules> vendorModules_;
    std::unique_ptr<DrmHalVTSVendorModule_V1> vendorModule_;
    std::vector<DrmHalVTSVendorModule_V1::ContentConfiguration> contentConfigurations_;
    std::string serviceName_;
    aidl::android::hardware::drm::Uuid aidlUuid_;
    std::vector<uint8_t> vendorUuid_;
    aidl::android::hardware::drm::SecurityLevel securityLevel_ =
            aidl::android::hardware::drm::SecurityLevel::DEFAULT;

    DrmBenchmarkWrapper(std::shared_ptr<aidl::android::hardware::drm::IDrmFactory> drmFactory,
                        std::unique_ptr<DrmHalVTSVendorModule_V1> vendorModule,
                        std::unique_ptr<drm_vts::VendorModules> vendorModules,
                        std::string serviceName, std::string packageName);

  public:
    static std::unique_ptr<DrmBenchmarkWrapper> newInstance(const std::string& serviceName,
                                                            const std::string& packageName);

    void setSecurityLevel(aidl::android::hardware::drm::SecurityLevel level);
    bool isValid() const;
    std::shared_ptr<aidl::android::hardware::drm::IDrmPlugin> getDrmPlugin() const;
    std::shared_ptr<aidl::android::hardware::drm::ICryptoPlugin> getCryptoPlugin() const;
    DrmHalVTSVendorModule_V1* getVendorModule() const;
    DrmHalVTSVendorModule_V1::ContentConfiguration getContent() const;
    std::string getServiceName() const;
    aidl::android::hardware::drm::SecurityLevel getSecurityLevel() const;

    std::vector<uint8_t> openSession();
    void closeSession(const std::vector<uint8_t>& sessionId);
    void provision();
    static std::vector<aidl::android::hardware::drm::KeyValue> toAidlKeyedVector(
            const std::map<std::string, std::string>& params);
    void getDecryptMemory(size_t size, size_t index,
                          aidl::android::hardware::drm::SharedBuffer& out);
    static std::array<uint8_t, 16> toStdArray(const std::vector<uint8_t>& vec);
    static aidl::android::hardware::drm::Uuid toUuid(const std::vector<uint8_t>& vec);
};

struct DecryptTestSession {
    std::vector<uint8_t> sessionId;
    std::unique_ptr<DrmHalVTSVendorModule_V1::ContentConfiguration> content;

    bool init(benchmark::State& state, aidl::android::hardware::drm::SecurityLevel secLevel,
              DrmBenchmarkWrapper* drmBenchmark);
    ~DecryptTestSession();

  private:
    DrmBenchmarkWrapper* drmBenchmark_ = nullptr;
};

std::vector<aidl::android::hardware::drm::SubSample> CreateSubSamples(int32_t msgSize,
                                                                      int numSubSamples = 16,
                                                                      int32_t clearBytes = 16);

void PerformDecryptWorkload(benchmark::State& state, aidl::android::hardware::drm::Mode mode,
                            const aidl::android::hardware::drm::Pattern& pattern,
                            aidl::android::hardware::drm::SecurityLevel sec_level,
                            DrmBenchmarkWrapper* drmBenchmark);

void PerformDelayedDecryptWorkload(benchmark::State& state, aidl::android::hardware::drm::Mode mode,
                                   const aidl::android::hardware::drm::Pattern& pattern,
                                   useconds_t sleepUs,
                                   aidl::android::hardware::drm::SecurityLevel sec_level,
                                   DrmBenchmarkWrapper* drmBenchmark);
