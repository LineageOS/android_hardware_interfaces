/*
 * Copyright (C) 2022 The Android Open Source Project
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

#include <VtsCoreUtil.h>
#include <aidl/android/hardware/wifi/IWifi.h>
#include <android-base/logging.h>
#include <wifi_system/supplicant_manager.h>

#include "wifi_aidl_test_utils.h"

using android::wifi_system::SupplicantManager;

// Helper methods to interact with wifi_aidl_test_utils
namespace SupplicantAidlTestUtils {
const std::string kWifiInstanceNameStr = std::string() + IWifi::descriptor + "/default";
const char* kWifiInstanceName = kWifiInstanceNameStr.c_str();

// Initialize the driver and firmware to STA mode using the vendor HAL.
bool initializeDriverAndFirmware(const std::string& wifi_instance_name) {
    // Skip if wifi instance is not set.
    if (wifi_instance_name == "") {
        return false;
    }
    if (getWifi(wifi_instance_name.c_str()) != nullptr) {
        std::shared_ptr<IWifiChip> wifi_chip = getWifiChip(wifi_instance_name.c_str());
        int mode_id;
        return configureChipToSupportConcurrencyType(wifi_chip, IfaceConcurrencyType::STA,
                                                     &mode_id);
    } else {
        LOG(WARNING) << __func__ << ": Vendor HAL not supported";
        return false;
    }
}

// Deinitialize the driver and firmware using the vendor HAL.
void deInitializeDriverAndFirmware(const std::string& wifi_instance_name) {
    // Skip if wifi instance is not set.
    if (wifi_instance_name == "") {
        return;
    }
    if (getWifi(wifi_instance_name.c_str()) != nullptr) {
        stopWifiService(wifi_instance_name.c_str());
    } else {
        LOG(WARNING) << __func__ << ": Vendor HAL not supported";
    }
}

bool waitForSupplicantState(bool is_running) {
    SupplicantManager supplicant_manager;
    int count = 50; /* wait at most 5 seconds for completion */
    while (count-- > 0) {
        if (supplicant_manager.IsSupplicantRunning() == is_running) {
            return true;
        }
        usleep(100000);
    }
    LOG(ERROR) << "Unable to " << (is_running ? "start" : "stop") << " supplicant";
    return false;
}

bool waitForSupplicantStart() {
    return waitForSupplicantState(true);
}

bool waitForSupplicantStop() {
    return waitForSupplicantState(false);
}

bool waitForWifiHalStop(const std::string& wifi_instance_name) {
    std::shared_ptr<IWifi> wifi = getWifi(wifi_instance_name.c_str());
    int count = 50; /* wait at most 5 seconds for completion */
    while (count-- > 0) {
        if (wifi != nullptr) {
            bool started = false;
            auto status = wifi->isStarted(&started);
            if (status.isOk() && !started) {
                return true;
            }
        }
        usleep(100000);
        wifi = getWifi(wifi_instance_name.c_str());
    }
    LOG(ERROR) << "Wifi HAL was not stopped";
    return false;
}

bool waitForFrameworkReady() {
    int waitCount = 15;
    do {
        // Check whether package service is ready or not.
        if (!testing::checkSubstringInCommandOutput("/system/bin/service check package",
                                                    ": not found")) {
            return true;
        }
        LOG(INFO) << "Framework is not ready";
        sleep(1);
    } while (waitCount-- > 0);
    return false;
}

bool useAidlService() {
    return isAidlServiceAvailable(kWifiInstanceName);
}

void startSupplicant() {
    // Retry the driver and firmware initialization if it fails the first time.
    if (!initializeDriverAndFirmware(kWifiInstanceName)) {
        sleep(1);
        ASSERT_TRUE(initializeDriverAndFirmware(kWifiInstanceName));
    }
    SupplicantManager supplicant_manager;
    ASSERT_TRUE(supplicant_manager.StartSupplicant());
    ASSERT_TRUE(supplicant_manager.IsSupplicantRunning());
}

bool tryToStopSupplicantService() {
    SupplicantManager supplicant_manager;
    if (!supplicant_manager.StopSupplicant()) {
        return false;
    }
    deInitializeDriverAndFirmware(kWifiInstanceName);
    return waitForSupplicantState(false);
}

void stopSupplicantService() {
    // Retry stopping the supplicant if it fails the first time.
    if (!tryToStopSupplicantService()) {
        sleep(1);
        ASSERT_TRUE(tryToStopSupplicantService());
    }
}

bool stopWifiFramework(const std::string& wifi_instance_name) {
    std::system("svc wifi disable");
    std::system("cmd wifi set-scan-always-available disabled");
    return waitForSupplicantStop() && waitForWifiHalStop(wifi_instance_name);
}

void initializeService() {
    // Retry stopping the Wifi framework if it fails the first time.
    if (!stopWifiFramework(kWifiInstanceName)) {
        sleep(1);
        ASSERT_TRUE(stopWifiFramework(kWifiInstanceName));
    }
    std::system("/system/bin/start");
    ASSERT_TRUE(waitForFrameworkReady());
    stopSupplicantService();
    startSupplicant();
}
}  // namespace SupplicantAidlTestUtils
