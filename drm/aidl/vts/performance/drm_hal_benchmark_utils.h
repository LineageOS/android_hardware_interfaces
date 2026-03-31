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
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <aidl/android/hardware/drm/ICryptoPlugin.h>
#include <aidl/android/hardware/drm/IDrmFactory.h>
#include <aidl/android/hardware/drm/IDrmPlugin.h>
#include <aidl/android/hardware/drm/SecurityLevel.h>
#include <aidl/android/hardware/drm/SharedBuffer.h>
#include <aidl/android/hardware/drm/Uuid.h>

#include "drm_hal_vendor_module_api.h"
#include "vendor_modules.h"

using namespace aidl::android::hardware::drm;

std::string HalBaseName(const std::string& fullname);
std::string HalFullName(const std::string& iface, const std::string& basename);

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
