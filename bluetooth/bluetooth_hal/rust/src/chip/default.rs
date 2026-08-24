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

//! Default chip provisioner implementation that performs basic state transitions.

use futures::future::BoxFuture;

use crate::chip::ChipProvisioner;

use crate::hal::HalSystem;
use crate::router::RouterHandle;
use std::sync::Arc;

/// A default chip provisioner that drives HAL state machine transitions without commands.
pub struct DefaultChipProvisioner;

impl Default for DefaultChipProvisioner {
    fn default() -> Self {
        Self::new()
    }
}

impl DefaultChipProvisioner {
    /// Creates a new instance of the default chip provisioner.
    pub fn new() -> Self {
        Self
    }
}

impl ChipProvisioner for DefaultChipProvisioner {
    fn initialize(&self, _sys: &Arc<HalSystem>, _router: &RouterHandle) {}

    fn pre_firmware_download(&self) -> BoxFuture<'_, bool> {
        Box::pin(async { true })
    }

    fn firmware_downloading(&self) -> BoxFuture<'_, bool> {
        Box::pin(async { true })
    }

    fn firmware_download_completed(&self) -> BoxFuture<'_, bool> {
        Box::pin(async { true })
    }

    fn firmware_ready(&self) -> BoxFuture<'_, bool> {
        Box::pin(async { true })
    }

    fn bt_chip_ready(&self) -> BoxFuture<'_, bool> {
        Box::pin(async { true })
    }

    fn reset_firmware(&self) -> BoxFuture<'_, bool> {
        Box::pin(async { true })
    }

    fn stop(&self) {}
}
