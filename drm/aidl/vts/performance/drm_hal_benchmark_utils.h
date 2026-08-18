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

#include <getopt.h>
#include <chrono>
#include <map>
#include <memory>
#include <string>

#include <unistd.h>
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
#include <aidl/android/hardware/drm/Mode.h>
#include <aidl/android/hardware/drm/Pattern.h>
#include <aidl/android/hardware/drm/SecurityLevel.h>
#include <aidl/android/hardware/drm/SharedBuffer.h>
#include <aidl/android/hardware/drm/SubSample.h>
#include <aidl/android/hardware/drm/Uuid.h>

#include "drm_hal_vendor_module_api.h"
#include "vendor_modules.h"

using namespace aidl::android::hardware::drm;

constexpr int SMALL_MESSAGE_SIZE = 64;
constexpr int MEDIUM_MESSAGE_SIZE = 1024;
constexpr int SD_480P_MESSAGE_SIZE = 8192;
constexpr int HD_720P_MESSAGE_SIZE = 16384;
constexpr int FHD_1080P_MESSAGE_SIZE = 32768;
constexpr int UHD_4K_MESSAGE_SIZE = 131072;
constexpr int AES_BLOCK_SIZE = 16;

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
    std::shared_ptr<IDrmFactory> drmFactory_;
    std::shared_ptr<IDrmPlugin> drmPlugin_;
    std::shared_ptr<ICryptoPlugin> cryptoPlugin_;
    std::unique_ptr<drm_vts::VendorModules> vendorModules_;
    std::unique_ptr<DrmHalVTSVendorModule_V1> vendorModule_;
    std::vector<DrmHalVTSVendorModule_V1::ContentConfiguration> contentConfigurations_;
    std::string service_name_;
    Uuid aidl_uuid_;
    std::vector<uint8_t> vendor_uuid_;
    SecurityLevel securityLevel_ = SecurityLevel::DEFAULT;

    DrmBenchmarkWrapper(std::shared_ptr<IDrmFactory> drmFactory,
                        std::unique_ptr<DrmHalVTSVendorModule_V1> vendorModule,
                        std::unique_ptr<drm_vts::VendorModules> vendorModules,
                        std::string service_name,
                        std::string packageName);

  public:
    static DrmBenchmarkWrapper* newInstance(const std::string& service_name, const std::string& packageName);

    void setSecurityLevel(SecurityLevel level);
    bool isValid() const;
    std::shared_ptr<IDrmPlugin> getDrmPlugin();
    std::shared_ptr<ICryptoPlugin> getCryptoPlugin();
    DrmHalVTSVendorModule_V1* getVendorModule();
    DrmHalVTSVendorModule_V1::ContentConfiguration getContent() const;
    std::string getServiceName();
    SecurityLevel getSecurityLevel();

    std::vector<uint8_t> openSession();
    void closeSession(const std::vector<uint8_t>& sessionId);
    void provision();
    static std::vector<KeyValue> toAidlKeyedVector(const std::map<std::string, std::string>& params);
    void getDecryptMemory(size_t size, size_t index, SharedBuffer& out);
    static std::array<uint8_t, 16> toStdArray(const std::vector<uint8_t>& vec);
};

struct DecryptTestSession {
    std::vector<uint8_t> sessionId;
    std::unique_ptr<DrmHalVTSVendorModule_V1::ContentConfiguration> content;

    bool init(benchmark::State& state, SecurityLevel secLevel, DrmBenchmarkWrapper* drmBenchmark);
    ~DecryptTestSession();

  private:
    DrmBenchmarkWrapper* drmBenchmark_ = nullptr;
};

std::vector<SubSample> CreateSubSamples(int32_t msgSize, int numSubSamples = 16,
                                        int32_t clearBytes = 16);

void PerformDecryptWorkload(benchmark::State& state, Mode mode, const Pattern& pattern,
                            SecurityLevel sec_level, DrmBenchmarkWrapper* drmBenchmark);

void PerformDelayedDecryptWorkload(benchmark::State& state, Mode mode, const Pattern& pattern,
                                   useconds_t sleepUs, SecurityLevel sec_level,
                                   DrmBenchmarkWrapper* drmBenchmark);
