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

#![allow(unused_imports, dead_code)]

//! Bluetooth HAL Chip Provisioning Module and trait definitions.

pub mod default;

pub use default::DefaultChipProvisioner;

use futures::future::BoxFuture;
use std::sync::Arc;

/// Factory function type for creating `ChipProvisioner` instances.
pub type ChipProvisionerFactory = Arc<dyn Fn() -> Arc<dyn ChipProvisioner> + Send + Sync>;

/// Interface for chip firmware download, reset, and initialization state machines.
#[cfg_attr(test, mockall::automock)]
pub trait ChipProvisioner: Send + Sync {
    /// Initializes the provisioner. Implementations can acquire a router handle
    /// via `crate::router()` to subscribe to state changes or send commands.
    fn initialize(&self);

    /// Prepares the chip hardware for firmware transfer (HalState::PreFirmwareDownload).
    fn pre_firmware_download(&self) -> BoxFuture<'_, bool>;

    /// Transmits the firmware binary payload to the chip (HalState::FirmwareDownloading).
    fn firmware_downloading(&self) -> BoxFuture<'_, bool>;

    /// Performs verification immediately following firmware download.
    fn firmware_download_completed(&self) -> BoxFuture<'_, bool>;

    /// Configures hardware parameters and vendor properties (HalState::FirmwareReady).
    fn firmware_ready(&self) -> BoxFuture<'_, bool>;

    /// Finalizes chip readiness before normal operation (HalState::BtChipReady).
    fn bt_chip_ready(&self) -> BoxFuture<'_, bool>;

    /// Resets the firmware on the Bluetooth chip asynchronously, returning `true` on success.
    fn reset_firmware(&self) -> BoxFuture<'_, bool>;

    /// Stops any ongoing chip provisioning activity or state machines.
    fn stop(&self);
}
