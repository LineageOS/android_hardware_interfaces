/*
 * Copyright 2026 The Android Open Source Project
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

#include "bluetooth_hal/test/mock/mock_async_chip_provisioner.h"
#include "bluetooth_hal/chip/async_chip_provisioner.h"

namespace bluetooth_hal::chip {

static MockAsyncChipProvisioner* g_mock = nullptr;

void MockAsyncChipProvisioner::SetMock(MockAsyncChipProvisioner* mock) {
    g_mock = mock;
}

MockAsyncChipProvisioner* MockAsyncChipProvisioner::GetMock() {
    return g_mock;
}

AsyncChipProvisioner::AsyncChipProvisioner() : worker_([](ChipProvisionMessage) {}) {}

AsyncChipProvisioner& AsyncChipProvisioner::GetProvisioner() {
    static AsyncChipProvisioner provisioner;
    return provisioner;
}

void AsyncChipProvisioner::PostInitialize(
        const std::function<void(::bluetooth_hal::HalState)> on_hal_state_update) {
    if (g_mock) {
        g_mock->PostInitialize(on_hal_state_update);
    }
}

void AsyncChipProvisioner::PostDownloadFirmware() {
    if (g_mock) {
        g_mock->PostDownloadFirmware();
    }
}

void AsyncChipProvisioner::PostResetFirmware() {
    if (g_mock) {
        g_mock->PostResetFirmware();
    }
}

void AsyncChipProvisioner::Stop() {
    if (g_mock) {
        g_mock->Stop();
    }
}

}  // namespace bluetooth_hal::chip
