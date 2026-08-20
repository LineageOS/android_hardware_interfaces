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

#include "drm_hal_benchmark_utils.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numeric>

#include <aidlcommonsupport/NativeHandle.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/sharedmem.h>
#include <cutils/native_handle.h>

#ifndef LOG_TAG
#define LOG_TAG "DrmBenchmark"
#endif
#include <log/log.h>

#include <aidl/android/hardware/drm/ProvisionRequest.h>
#include <aidl/android/hardware/drm/ProvideProvisionResponseResult.h>
#include <aidl/android/hardware/drm/Status.h>

using namespace aidl::android::hardware::drm;

double StatisticsPercentile(const std::vector<double>& v, double p) {
    if (v.empty()) return 0.0;
    if (v.size() == 1) return v[0];
    p = std::clamp(p, 0.0, 1.0);
    std::vector<double> copy = v;
    std::sort(copy.begin(), copy.end());
    double rank = p * (copy.size() - 1);
    size_t low = static_cast<size_t>(std::floor(rank));
    size_t high = static_cast<size_t>(std::ceil(rank));
    double weight = rank - low;
    return copy[low] * (1.0 - weight) + copy[high] * weight;
}

double StatisticsP50(const std::vector<double>& v) {
    return StatisticsPercentile(v, 0.50);
}

double StatisticsP75(const std::vector<double>& v) {
    return StatisticsPercentile(v, 0.75);
}

double StatisticsP95(const std::vector<double>& v) {
    return StatisticsPercentile(v, 0.95);
}

double StatisticsP99(const std::vector<double>& v) {
    return StatisticsPercentile(v, 0.99);
}

double StatisticsMin(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    return *std::min_element(v.begin(), v.end());
}

double StatisticsMax(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    return *std::max_element(v.begin(), v.end());
}

double StatisticsMean(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    double sum = std::accumulate(v.begin(), v.end(), 0.0);
    return sum / v.size();
}

void ReportLatencyStats(benchmark::State& state, const std::vector<double>& latencies_us) {
    if (latencies_us.empty()) return;
    state.counters["P50_us"] = StatisticsP50(latencies_us);
    state.counters["P75_us"] = StatisticsP75(latencies_us);
    state.counters["P95_us"] = StatisticsP95(latencies_us);
    state.counters["P99_us"] = StatisticsP99(latencies_us);
    state.counters["Max_us"] = StatisticsMax(latencies_us);
    state.counters["Min_us"] = StatisticsMin(latencies_us);
    state.counters["Mean_us"] = StatisticsMean(latencies_us);
    state.counters["Total_Iterations"] = latencies_us.size();
}

std::string HalBaseName(const std::string& fullname) {
    auto idx = fullname.find_last_of('/');
    if (idx == std::string::npos) {
        return fullname;
    }
    return fullname.substr(idx + 1);
}

std::string HalFullName(const std::string& iface, const std::string& basename) {
    return iface + '/' + basename;
}

DrmBenchmarkWrapper::DrmBenchmarkWrapper(std::shared_ptr<IDrmFactory> drmFactory,
                                         std::unique_ptr<DrmHalVTSVendorModule_V1> vendorModule,
                                         std::unique_ptr<drm_vts::VendorModules> vendorModules,
                                         std::string service_name,
                                         std::string packageName)
    : drmFactory_(drmFactory), vendorModules_(std::move(vendorModules)), vendorModule_(std::move(vendorModule)), service_name_(service_name) {
    contentConfigurations_ = vendorModule_->getContentConfigurations();
    vendor_uuid_ = vendorModule_->getUUID();
    std::array<uint8_t, 16> a{};
    std::copy_n(vendor_uuid_.begin(), std::min(vendor_uuid_.size(), a.size()), a.begin());
    aidl_uuid_ = Uuid{a};

    drmFactory_->createDrmPlugin(aidl_uuid_, packageName, &drmPlugin_);

    std::vector<uint8_t> initVec;
    drmFactory_->createCryptoPlugin(aidl_uuid_, initVec, &cryptoPlugin_);
}

DrmBenchmarkWrapper* DrmBenchmarkWrapper::newInstance(const std::string& service_name, const std::string& packageName) {
#if defined(__LP64__)
    const char* kModulePath = "/data/local/tmp/64/lib";
#else
    const char* kModulePath = "/data/local/tmp/32/lib";
#endif
    auto vendorModules = std::make_unique<drm_vts::VendorModules>(kModulePath);

    if (vendorModules->getPathList().size() == 0) {
        std::cerr << "WARNING: No vendor modules found in " << kModulePath << std::endl;
        return nullptr;
    }

    std::string halName = HalBaseName(service_name);
    DrmHalVTSVendorModule_V1* module = nullptr;
    module = static_cast<DrmHalVTSVendorModule_V1*>(vendorModules->getModuleByName(halName));

    if (!module) {
         std::cerr << "WARNING: Could not load module for " << halName << std::endl;
         return nullptr;
    }
    std::unique_ptr<DrmHalVTSVendorModule_V1> vendorModule(module);

    const std::string kDrmIface = "android.hardware.drm.IDrmFactory";
    const std::string drmInstance = HalFullName(kDrmIface, service_name);
    auto drmFactory = IDrmFactory::fromBinder(
            ::ndk::SpAIBinder(AServiceManager_waitForService(drmInstance.c_str())));
    if (!drmFactory) {
        std::cerr << "Error: unable to find drm factory service named " << drmInstance
                  << std::endl;
        return nullptr;
    }

    CryptoSchemes schemes{};
    auto ret = drmFactory->getSupportedCryptoSchemes(&schemes);

    std::array<uint8_t, 16> vendor_uuid_arr{};
    std::vector<uint8_t> vendor_u_vec = vendorModule->getUUID();
    std::copy_n(vendor_u_vec.begin(), std::min(vendor_u_vec.size(), (size_t)16), vendor_uuid_arr.begin());
    Uuid uid{vendor_uuid_arr};
    if (!ret.isOk() || !std::count(schemes.uuids.begin(), schemes.uuids.end(), uid)) {
        std::cerr << "Crypto scheme not supported for " << drmInstance << std::endl;
        return nullptr;
    }

    return new DrmBenchmarkWrapper(drmFactory, std::move(vendorModule), std::move(vendorModules), service_name, packageName);
}

void DrmBenchmarkWrapper::setSecurityLevel(SecurityLevel level) {
    securityLevel_ = level;
}

bool DrmBenchmarkWrapper::isValid() const {
    return drmPlugin_ != nullptr && cryptoPlugin_ != nullptr;
}

std::shared_ptr<IDrmPlugin> DrmBenchmarkWrapper::getDrmPlugin() { return drmPlugin_; }
std::shared_ptr<ICryptoPlugin> DrmBenchmarkWrapper::getCryptoPlugin() { return cryptoPlugin_; }
DrmHalVTSVendorModule_V1* DrmBenchmarkWrapper::getVendorModule() { return vendorModule_.get(); }

DrmHalVTSVendorModule_V1::ContentConfiguration DrmBenchmarkWrapper::getContent() const {
    if (!contentConfigurations_.empty()) {
        return contentConfigurations_[0];
    }
    return {};
}

std::string DrmBenchmarkWrapper::getServiceName() { return service_name_; }

SecurityLevel DrmBenchmarkWrapper::getSecurityLevel() { return securityLevel_; }

std::vector<uint8_t> DrmBenchmarkWrapper::openSession() {
    std::vector<uint8_t> sessionId;
    int attempt = 0;
    while (attempt++ < 3) {
        auto ret = drmPlugin_->openSession(securityLevel_, &sessionId);
        if (ret.getServiceSpecificError() == static_cast<int>(Status::ERROR_DRM_NOT_PROVISIONED)) {
            provision();
        } else {
            if (!ret.isOk()) {
                ALOGE("openSession failed with error code: %d, description: %s",
                      ret.getServiceSpecificError(),
                      ret.getDescription().c_str());
            }
            break;
        }
    }
    return sessionId;
}

void DrmBenchmarkWrapper::closeSession(const std::vector<uint8_t>& sessionId) {
    drmPlugin_->closeSession(sessionId);
}

void DrmBenchmarkWrapper::provision() {
    ALOGD("provision() called");
    std::string certificateType;
    std::string certificateAuthority;
    std::vector<uint8_t> provisionRequest;
    std::string defaultUrl;
    ProvisionRequest result;
    auto ret = drmPlugin_->getProvisionRequest(certificateType, certificateAuthority, &result);

    if (ret.isOk()) {
        provisionRequest = result.request;
        defaultUrl = result.defaultUrl;
    } else {
         ALOGD("getProvisionRequest failed: %s", ret.getDescription().c_str());
    }

    if (provisionRequest.size() > 0) {
        ALOGD("Got provision request of size %zu", provisionRequest.size());
        std::vector<uint8_t> response =
                vendorModule_->handleProvisioningRequest(provisionRequest, defaultUrl);
        if (response.size() > 0) {
            ALOGD("Got provision response of size %zu", response.size());
            ProvideProvisionResponseResult res;
            auto res_ret = drmPlugin_->provideProvisionResponse(response, &res);
            if (!res_ret.isOk()) {
                ALOGD("provideProvisionResponse failed: %s", res_ret.getDescription().c_str());
            } else {
                ALOGD("provideProvisionResponse success");
            }
        } else {
            ALOGD("handleProvisioningRequest returned empty response");
        }
    } else {
        ALOGD("Empty provision request generated");
    }
}

std::vector<KeyValue> DrmBenchmarkWrapper::toAidlKeyedVector(const std::map<std::string, std::string>& params) {
    std::vector<KeyValue> stdKeyedVector;
    for (auto it = params.begin(); it != params.end(); ++it) {
        KeyValue keyValue;
        keyValue.key = it->first;
        keyValue.value = it->second;
        stdKeyedVector.push_back(keyValue);
    }
    return stdKeyedVector;
}

void DrmBenchmarkWrapper::getDecryptMemory(size_t size, size_t index, SharedBuffer& out) {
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

std::array<uint8_t, 16> DrmBenchmarkWrapper::toStdArray(const std::vector<uint8_t>& vec) {
    std::array<uint8_t, 16> arr{};
    size_t size = std::min(vec.size(), (size_t)16);
    std::copy_n(vec.begin(), size, arr.begin());
    return arr;
}

bool DecryptTestSession::init(benchmark::State& state, SecurityLevel secLevel,
                              DrmBenchmarkWrapper* drmBenchmark) {
    if (!drmBenchmark || !drmBenchmark->isValid()) {
        state.SkipWithError("DRM benchmark wrapper is null or invalid");
        return false;
    }
    drmBenchmark_ = drmBenchmark;
    drmBenchmark_->setSecurityLevel(secLevel);
    sessionId = drmBenchmark_->openSession();
    if (sessionId.empty()) {
        state.SkipWithError("Failed to open session");
        return false;
    }
    content = std::make_unique<DrmHalVTSVendorModule_V1::ContentConfiguration>(
            drmBenchmark_->getContent());
    if (content->keys.empty()) {
        state.SkipWithError("No keys in content config");
        return false;
    }
    KeyRequest result;
    auto ret = drmBenchmark_->getDrmPlugin()->getKeyRequest(
            sessionId, content->initData, content->mimeType, KeyType::STREAMING,
            DrmBenchmarkWrapper::toAidlKeyedVector(content->optionalParameters), &result);
    if (!ret.isOk()) {
        state.SkipWithError("Failed to getKeyRequest");
        return false;
    }
    std::vector<uint8_t> keyResponse =
            drmBenchmark_->getVendorModule()->handleKeyRequest(result.request, content->serverUrl);
    KeySetId keySetIdResult;
    auto res = drmBenchmark_->getDrmPlugin()->provideKeyResponse(sessionId, keyResponse,
                                                                 &keySetIdResult);
    if (!res.isOk()) {
        state.SkipWithError("Failed to provideKeyResponse");
        return false;
    }
    drmBenchmark_->getCryptoPlugin()->setMediaDrmSession(sessionId);
    return true;
}

DecryptTestSession::~DecryptTestSession() {
    if (drmBenchmark_ && !sessionId.empty()) {
        drmBenchmark_->closeSession(sessionId);
    }
}

std::vector<SubSample> CreateSubSamples(int32_t msgSize, int numSubSamples, int32_t clearBytes) {
    std::vector<SubSample> subSamples;
    if (msgSize <= 0) return subSamples;
    if (numSubSamples <= 0) numSubSamples = 1;
    int32_t bytesPerFrag = msgSize / numSubSamples;
    if (bytesPerFrag == 0) {
        numSubSamples = 1;
        bytesPerFrag = msgSize;
    }
    subSamples.reserve(numSubSamples);
    for (int i = 0; i < numSubSamples; ++i) {
        int32_t currentFrag =
                (i == numSubSamples - 1) ? (msgSize - i * bytesPerFrag) : bytesPerFrag;
        int32_t clear = std::min(clearBytes, currentFrag);
        int32_t encrypted = currentFrag - clear;
        subSamples.push_back({.numBytesOfClearData = clear, .numBytesOfEncryptedData = encrypted});
    }
    return subSamples;
}

void PerformDecryptWorkload(benchmark::State& state, Mode mode, const Pattern& pattern,
                            SecurityLevel sec_level, DrmBenchmarkWrapper* drmBenchmark) {
    int msgSize = state.range(0);
    DecryptTestSession session;
    if (!session.init(state, sec_level, drmBenchmark)) {
        return;
    }

    const auto& key = session.content->keys[0];
    std::vector<uint8_t> iv(AES_BLOCK_SIZE, 0);
    const std::vector<SubSample> subSamples = CreateSubSamples(msgSize);

    SharedBuffer sourceBuffer;
    drmBenchmark->getDecryptMemory(msgSize * 2, 0, sourceBuffer);

    DecryptArgs args;
    args.secure = key.isSecure;
    args.keyId = key.keyId;
    args.iv = iv;
    args.mode = mode;
    args.pattern = pattern;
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
        auto start = std::chrono::high_resolution_clock::now();
        int32_t bytesWritten = 0;
        auto res = drmBenchmark->getCryptoPlugin()->decrypt(args, &bytesWritten);
        auto end = std::chrono::high_resolution_clock::now();
        if (!res.isOk()) {
            state.SkipWithError("Failed to decrypt");
            break;
        }
        std::chrono::duration<double> elapsed = end - start;
        state.SetIterationTime(elapsed.count());
    }
}

void PerformDelayedDecryptWorkload(benchmark::State& state, Mode mode, const Pattern& pattern,
                                   useconds_t sleepUs, SecurityLevel sec_level,
                                   DrmBenchmarkWrapper* drmBenchmark) {
    int msgSize = state.range(0);
    DecryptTestSession session;
    if (!session.init(state, sec_level, drmBenchmark)) {
        return;
    }

    const auto& key = session.content->keys[0];
    std::vector<uint8_t> iv(AES_BLOCK_SIZE, 0);
    const std::vector<SubSample> subSamples = CreateSubSamples(msgSize);

    SharedBuffer sourceBuffer;
    drmBenchmark->getDecryptMemory(msgSize * 2, 0, sourceBuffer);

    DecryptArgs args;
    args.secure = key.isSecure;
    args.keyId = key.keyId;
    args.iv = iv;
    args.mode = mode;
    args.pattern = pattern;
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

    std::vector<double> latencies_us;
    latencies_us.reserve(state.max_iterations);

    uint8_t counter = 0;
    for (auto _ : state) {
        if (sleepUs > 0) {
            usleep(sleepUs);
        }
        args.iv[0] = ++counter;

        auto start = std::chrono::high_resolution_clock::now();
        int32_t bytesWritten = 0;
        auto res = drmBenchmark->getCryptoPlugin()->decrypt(args, &bytesWritten);
        auto end = std::chrono::high_resolution_clock::now();
        if (!res.isOk()) {
            state.SkipWithError("Failed to decrypt");
            break;
        }
        std::chrono::duration<double, std::micro> elapsed_us = end - start;
        latencies_us.push_back(elapsed_us.count());

        std::chrono::duration<double> elapsed_sec = end - start;
        state.SetIterationTime(elapsed_sec.count());
    }

    ReportLatencyStats(state, latencies_us);
}
