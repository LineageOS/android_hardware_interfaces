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

//! Bluetooth HAL Transport Backend Traits.

#![allow(unused_imports, dead_code)]

use futures::future::BoxFuture;
use futures::stream::BoxStream;

use crate::packet::Packet;
use crate::transport::{Result, TransportType};
use crate::types::HalState;

// Explicit hardware communication traits interface for underlying channels.
#[cfg_attr(test, mockall::automock)]
pub trait TransportBackend: Send + Sync {
    // Retrieves the specific `TransportType`.
    fn transport_type(&self) -> TransportType;

    /// Explicit teardown hook called by shell framework wrappers upon release.
    ///
    /// WARNING: Implementations MUST also call this (or perform equivalent cleanup)
    /// in their `Drop` implementation to ensure automatic hardware shutdown when
    /// the last `ActiveTransport` reference is dropped.
    fn shutdown_hardware(&self);

    // Informs busy states.
    fn set_hci_router_busy(&self, is_busy: bool);

    // Receives updates when underlying chip logic triggers new execution states.
    fn notify_hal_state_change(&self, hal_state: HalState);

    // Transmits a single `Packet` payload.
    fn write(&self, packet: Packet) -> BoxFuture<'_, Result<()>>;

    // Subscribes to received packets stream.
    fn read(&self) -> BoxStream<'static, Result<Packet>>;
}
