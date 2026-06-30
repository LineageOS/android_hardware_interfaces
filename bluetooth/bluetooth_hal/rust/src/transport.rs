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

//! Bluetooth HAL Transport Module.

mod backend;

use futures::stream::BoxStream;
use std::collections::HashMap;
use std::sync::{Arc, Weak};
use std::{fmt, io, result};
use thiserror::Error;

use crate::hal_enum;
use crate::packet::Packet;
use crate::transport::backend::TransportBackend;
use crate::types::HalState;

pub type Result<T> = result::Result<T, TransportError>;

pub const MAX_TRANSPORT_TYPES: i32 = 1000;

#[hal_enum(i32)]
#[derive(Default, Hash)]
pub enum TransportType {
    Default = 0,
    UartH4 = 1,
    VendorStart = 100,
    VendorEnd = 199, // Reserve types from 100 to 199 for vendors.
    #[default]
    Unknown = 1000,
}

pub type FactoryFn = Arc<dyn Fn() -> Result<Box<dyn TransportBackend>> + Send + Sync>;

#[derive(Error, Debug)]
pub enum TransportError {
    #[error("Invalid packet received")]
    InvalidPacket,
    #[error("Packet too short to parse: {0} bytes needed")]
    PacketTooShort(usize),
    #[error("Unsupported HCI packet type: {0:#X}")]
    UnsupportedType(u8),
    #[error("Underlying I/O Error: {0}")]
    IoError(#[from] io::Error),
    #[error("Hardware/System failure error: {0}")]
    HardwareError(String),
}

#[cfg_attr(test, mockall::automock)]
pub trait TransportManager: Send + Sync {
    fn acquire_transport(&mut self, requested_type: TransportType) -> Result<ActiveTransport>;

    fn register_transport_factory(
        &mut self,
        requested_type: TransportType,
        factory: FactoryFn,
    ) -> bool;

    fn unregister_transport_factory(&mut self, requested_type: TransportType) -> bool;

    fn notify_hal_state_change(&self, hal_state: HalState);
}

pub struct TransportManagerImpl {
    active_transports: HashMap<TransportType, Weak<dyn TransportBackend>>,
    registered_factories: HashMap<TransportType, FactoryFn>,
    priorities: Vec<TransportType>,
}

impl TransportManagerImpl {
    pub fn new(priorities: Vec<TransportType>) -> Self {
        Self { active_transports: HashMap::new(), registered_factories: HashMap::new(), priorities }
    }
}

impl TransportManager for TransportManagerImpl {
    fn acquire_transport(&mut self, requested_type: TransportType) -> Result<ActiveTransport> {
        // Clean up dead references first.
        self.active_transports.retain(|_, weak_ref| weak_ref.upgrade().is_some());

        // Determine which types to try (explicit request or loop through priorities).
        let types_to_try = if requested_type == TransportType::Unknown {
            self.priorities.clone()
        } else {
            vec![requested_type]
        };

        for transport_type in types_to_try {
            // Check if there is already an active upgraded reference for this type.
            if let Some(weak_inst) = self.active_transports.get(&transport_type) {
                if let Some(arc_inst) = weak_inst.upgrade() {
                    return Ok(ActiveTransport::new(arc_inst));
                }
            }

            if let Some(factory) = self.registered_factories.get(&transport_type).cloned() {
                match factory() {
                    Ok(new_instance) => {
                        let arc_inst: Arc<dyn TransportBackend> = Arc::from(new_instance);
                        self.active_transports.insert(transport_type, Arc::downgrade(&arc_inst));
                        return Ok(ActiveTransport::new(arc_inst));
                    }
                    Err(error) => {
                        log::warn!(
                            "Failed to build transport for type {:?}: {:?}",
                            transport_type,
                            error
                        );
                    }
                }
            }
        }

        Err(TransportError::HardwareError(format!(
            "Failed to acquire transport for type {:?}",
            requested_type
        )))
    }

    fn register_transport_factory(
        &mut self,
        requested_type: TransportType,
        factory: FactoryFn,
    ) -> bool {
        self.registered_factories.insert(requested_type, factory);
        true
    }

    fn unregister_transport_factory(&mut self, requested_type: TransportType) -> bool {
        self.registered_factories.remove(&requested_type).is_some()
    }

    fn notify_hal_state_change(&self, hal_state: HalState) {
        for weak_inst in self.active_transports.values() {
            if let Some(arc_inst) = weak_inst.upgrade() {
                arc_inst.notify_hal_state_change(hal_state);
            }
        }
    }
}

impl Default for TransportManagerImpl {
    fn default() -> Self {
        Self::new(vec![TransportType::UartH4])
    }
}

// A high-level ergonomic handle to an active transport backend.
// Automatically shuts down hardware when the last handle is dropped.
#[derive(Clone)]
pub struct ActiveTransport {
    backend: Arc<dyn TransportBackend>,
}

impl fmt::Debug for ActiveTransport {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("ActiveTransport").field("transport_type", &self.transport_type()).finish()
    }
}

impl ActiveTransport {
    pub fn new(backend: Arc<dyn TransportBackend>) -> Self {
        Self { backend }
    }

    // Transmits a single `Packet`.
    pub async fn write(&self, packet: Packet) -> Result<()> {
        self.backend.write(packet).await
    }

    // Returns a stream of received `Packet`s.
    pub fn read(&self) -> BoxStream<'static, Result<Packet>> {
        self.backend.read()
    }

    // Returns the transport type.
    pub fn transport_type(&self) -> TransportType {
        self.backend.transport_type()
    }

    // Manually triggers hardware shutdown.
    pub fn shutdown(&self) {
        self.backend.shutdown_hardware();
    }
}
