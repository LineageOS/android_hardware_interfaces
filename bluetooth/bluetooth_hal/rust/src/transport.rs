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

pub mod backend;
pub mod hci_packet_rescuer;
pub mod packetizer;
pub mod root_canal;
mod uart_h4;

pub use packetizer::H4Packetizer;

use futures::stream::BoxStream;
use std::collections::HashMap;
use std::sync::{Arc, Weak};
use std::{fmt, io, result};
use thiserror::Error;

use crate::hal::HalSystem;
use crate::hal_enum;
use crate::packet::Packet;
use crate::transport::backend::TransportBackend;
use crate::transport::root_canal::RootCanalTransport;
use crate::types::HalState;

pub type Result<T> = result::Result<T, TransportError>;

pub const MAX_TRANSPORT_TYPES: i32 = 1000;

#[hal_enum(i32)]
#[derive(Default, Hash)]
pub enum TransportType {
    Default = 0,
    UartH4 = 1,
    RootCanal = 99,
    VendorStart = 100,
    VendorEnd = 199, // Reserve types from 100 to 199 for vendors.
    #[default]
    Unknown = 1000,
}

pub type FactoryFn =
    Arc<dyn Fn(&Arc<HalSystem>) -> Result<Box<dyn TransportBackend>> + Send + Sync>;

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
    system: Arc<HalSystem>,
    active_transports: HashMap<TransportType, Weak<dyn TransportBackend>>,
    registered_factories: HashMap<TransportType, FactoryFn>,
    priorities: Vec<TransportType>,
}

impl TransportManagerImpl {
    pub fn new(system: Arc<HalSystem>, priorities: Vec<TransportType>) -> Self {
        Self {
            system,
            active_transports: HashMap::new(),
            registered_factories: HashMap::new(),
            priorities,
        }
    }

    /// Returns a reference to the `HalSystem` context.
    pub fn system(&self) -> &Arc<HalSystem> {
        &self.system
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

        for &transport_type in &types_to_try {
            // Check if there is already an active upgraded reference for this type.
            if let Some(weak_inst) = self.active_transports.get(&transport_type) {
                if let Some(arc_inst) = weak_inst.upgrade() {
                    return Ok(ActiveTransport::new(Arc::clone(&self.system), arc_inst));
                }
            }

            if let Some(factory) = self.registered_factories.get(&transport_type).cloned() {
                match factory(&self.system) {
                    Ok(new_instance) => {
                        let arc_inst: Arc<dyn TransportBackend> = Arc::from(new_instance);
                        self.active_transports.insert(transport_type, Arc::downgrade(&arc_inst));
                        return Ok(ActiveTransport::new(Arc::clone(&self.system), arc_inst));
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

        // Fallback to RootCanalTransport when requested explicitly, included in priorities,
        // or Default is requested with an empty active transport list.
        if requested_type == TransportType::RootCanal
            || types_to_try.contains(&TransportType::RootCanal)
            || (requested_type == TransportType::Default && self.active_transports.is_empty())
        {
            if let Ok(rc_transport) = RootCanalTransport::new(Arc::clone(&self.system)) {
                let arc_inst: Arc<dyn TransportBackend> = Arc::new(rc_transport);
                self.active_transports.insert(TransportType::RootCanal, Arc::downgrade(&arc_inst));
                if requested_type != TransportType::RootCanal {
                    self.active_transports.insert(requested_type, Arc::downgrade(&arc_inst));
                }
                return Ok(ActiveTransport::new(Arc::clone(&self.system), arc_inst));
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

// A high-level ergonomic handle to an active transport backend.
// Automatically shuts down hardware when the last handle is dropped.
#[derive(Clone)]
pub struct ActiveTransport {
    system: Arc<HalSystem>,
    backend: Arc<dyn TransportBackend>,
}

impl fmt::Debug for ActiveTransport {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("ActiveTransport").field("transport_type", &self.transport_type()).finish()
    }
}

impl ActiveTransport {
    pub fn new(system: Arc<HalSystem>, backend: Arc<dyn TransportBackend>) -> Self {
        Self { system, backend }
    }

    /// Accesses the `HalSystem` infrastructure context.
    pub fn system(&self) -> &Arc<HalSystem> {
        &self.system
    }

    /// Accesses the underlying `TransportBackend`.
    pub fn backend(&self) -> &Arc<dyn TransportBackend> {
        &self.backend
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

#[cfg(test)]
mod tests {
    use super::{Result, *};
    use futures::future::BoxFuture;
    use googletest::prelude::*;
    use std::sync::Mutex;

    struct TestBackend {
        shutdown_called: Arc<Mutex<bool>>,
    }

    impl TransportBackend for TestBackend {
        fn transport_type(&self) -> TransportType {
            TransportType::UartH4
        }
        fn shutdown_hardware(&self) {
            let mut guard = self.shutdown_called.lock().unwrap();
            *guard = true;
        }
        fn set_hci_router_busy(&self, _is_busy: bool) {}
        fn notify_hal_state_change(&self, _hal_state: HalState) {}
        fn write(&self, _packet: Packet) -> BoxFuture<'_, Result<()>> {
            Box::pin(async { Ok(()) })
        }
        fn read(&self) -> BoxStream<'static, Result<Packet>> {
            Box::pin(futures::stream::empty())
        }
    }

    impl Drop for TestBackend {
        fn drop(&mut self) {
            self.shutdown_hardware();
        }
    }

    type TestResult = std::result::Result<(), Box<dyn std::error::Error>>;

    fn create_test_system() -> Arc<HalSystem> {
        Arc::new(HalSystem::new().expect("Failed to create HalSystem"))
    }

    // --- acquire_transport Tests ---

    #[googletest::test]
    fn test_acquire_transport_explicit_type_success() -> TestResult {
        let rt = tokio::runtime::Runtime::new()?;
        let _guard = rt.enter();
        // Given: A TransportManagerImpl with a registered factory for UartH4.
        let mut manager =
            TransportManagerImpl::new(create_test_system(), vec![TransportType::UartH4]);

        manager.register_transport_factory(
            TransportType::UartH4,
            Arc::new(move |_sys| {
                let mut mock = backend::MockTransportBackend::new();
                mock.expect_transport_type().returning(|| TransportType::UartH4);
                mock.expect_shutdown_hardware().returning(|| ());
                Ok(Box::new(mock) as Box<dyn TransportBackend>)
            }),
        );

        // When: acquire_transport is called explicitly for UartH4.
        let transport = manager.acquire_transport(TransportType::UartH4)?;

        // Then: The operation succeeds and returns a UartH4 transport.
        expect_that!(transport.transport_type(), eq(TransportType::UartH4));
        Ok(())
    }

    #[googletest::test]
    fn test_acquire_transport_caching_returns_same_backend() -> TestResult {
        let rt = tokio::runtime::Runtime::new()?;
        let _guard = rt.enter();
        // Given: An active transport successfully acquired.
        let mut manager =
            TransportManagerImpl::new(create_test_system(), vec![TransportType::UartH4]);
        let shutdown_tracker = Arc::new(Mutex::new(false));

        // Track factory invocations to verify caching.
        let factory_invocations = Arc::new(Mutex::new(0));

        let factory_shutdown = shutdown_tracker.clone();
        let factory_count = factory_invocations.clone();
        manager.register_transport_factory(
            TransportType::UartH4,
            Arc::new(move |_sys| {
                let mut count_guard = factory_count.lock().unwrap();
                *count_guard += 1;

                let backend = TestBackend { shutdown_called: factory_shutdown.clone() };
                Ok(Box::new(backend) as Box<dyn TransportBackend>)
            }),
        );

        let first_acquisition = manager.acquire_transport(TransportType::UartH4)?;

        // When: The same transport is requested again.
        let second_acquisition = manager.acquire_transport(TransportType::UartH4)?;

        // Then:
        // 1. Both acquisitions are successful.
        // 2. The factory is only called once (caching hit).
        // 3. Dropping the first handle does not trigger shutdown because the second is active.
        expect_that!(*factory_invocations.lock().unwrap(), eq(1));

        drop(first_acquisition);
        expect_that!(*shutdown_tracker.lock().unwrap(), eq(false));

        // 4. Dropping the last handle triggers hardware shutdown.
        drop(second_acquisition);
        expect_that!(*shutdown_tracker.lock().unwrap(), eq(true));
        Ok(())
    }

    #[googletest::test]
    fn test_acquire_transport_recreates_backend_after_drop() -> TestResult {
        let rt = tokio::runtime::Runtime::new()?;
        let _guard = rt.enter();
        // Given: An active transport acquired and then immediately dropped.
        let mut manager =
            TransportManagerImpl::new(create_test_system(), vec![TransportType::UartH4]);
        let shutdown_tracker = Arc::new(Mutex::new(false));
        let factory_invocations = Arc::new(Mutex::new(0));

        let factory_shutdown = shutdown_tracker.clone();
        let factory_count = factory_invocations.clone();
        manager.register_transport_factory(
            TransportType::UartH4,
            Arc::new(move |_sys| {
                let mut count_guard = factory_count.lock().unwrap();
                *count_guard += 1;

                let backend = TestBackend { shutdown_called: factory_shutdown.clone() };
                Ok(Box::new(backend) as Box<dyn TransportBackend>)
            }),
        );

        let first_acquisition = manager.acquire_transport(TransportType::UartH4)?;
        drop(first_acquisition);
        expect_that!(*shutdown_tracker.lock().unwrap(), eq(true));

        // Reset shutdown state tracker.
        *shutdown_tracker.lock().unwrap() = false;

        // When: Re-acquiring after the previous handle has died.
        let second_acquisition = manager.acquire_transport(TransportType::UartH4)?;

        // Then: A new instance is created, indicating the factory is invoked a second time.
        expect_that!(*factory_invocations.lock().unwrap(), eq(2));
        expect_that!(*shutdown_tracker.lock().unwrap(), eq(false));

        drop(second_acquisition);
        expect_that!(*shutdown_tracker.lock().unwrap(), eq(true));
        Ok(())
    }

    #[googletest::test]
    fn test_acquire_transport_unknown_loops_priorities() -> TestResult {
        let rt = tokio::runtime::Runtime::new()?;
        let _guard = rt.enter();
        // Given: A TransportManagerImpl with UartH4 as fallback priority.
        // VendorStart factory is NOT registered, but UartH4 IS.
        let mut manager = TransportManagerImpl::new(
            create_test_system(),
            vec![TransportType::VendorStart, TransportType::UartH4],
        );

        manager.register_transport_factory(
            TransportType::UartH4,
            Arc::new(move |_sys| {
                let mut mock = backend::MockTransportBackend::new();
                mock.expect_transport_type().returning(|| TransportType::UartH4);
                mock.expect_shutdown_hardware().returning(|| ());
                Ok(Box::new(mock) as Box<dyn TransportBackend>)
            }),
        );

        // When: acquire_transport is called with Unknown type.
        let transport = manager.acquire_transport(TransportType::Unknown)?;

        // Then: The operation falls back and successfully acquires UartH4.
        expect_that!(transport.transport_type(), eq(TransportType::UartH4));
        Ok(())
    }

    #[googletest::test]
    fn test_acquire_transport_unregistered_factory_fails() -> TestResult {
        let rt = tokio::runtime::Runtime::new()?;
        let _guard = rt.enter();
        // Given: A TransportManagerImpl with no factories registered.
        let mut manager =
            TransportManagerImpl::new(create_test_system(), vec![TransportType::UartH4]);

        // When: acquire_transport is called.
        let result = manager.acquire_transport(TransportType::UartH4);

        // Then: It fails with a HardwareError.
        expect_that!(result, err(anything()));
        Ok(())
    }

    #[googletest::test]
    fn test_acquire_transport_factory_error_fails() -> TestResult {
        let rt = tokio::runtime::Runtime::new()?;
        let _guard = rt.enter();
        // Given: A TransportManagerImpl with a factory returning error.
        let mut manager =
            TransportManagerImpl::new(create_test_system(), vec![TransportType::UartH4]);
        manager.register_transport_factory(
            TransportType::UartH4,
            Arc::new(|_| Err(TransportError::HardwareError("Factory failed".to_string()))),
        );

        // When: acquire_transport is called.
        let result = manager.acquire_transport(TransportType::UartH4);

        // Then: It fails with a HardwareError.
        expect_that!(result, err(anything()));
        Ok(())
    }

    // --- register & unregister Tests ---

    #[googletest::test]
    fn test_register_and_unregister_transport_factory() -> TestResult {
        let rt = tokio::runtime::Runtime::new()?;
        let _guard = rt.enter();
        // Given: A TransportManagerImpl.
        let mut manager =
            TransportManagerImpl::new(create_test_system(), vec![TransportType::UartH4]);

        manager.register_transport_factory(
            TransportType::UartH4,
            Arc::new(move |_sys| {
                let mut mock = backend::MockTransportBackend::new();
                mock.expect_transport_type().returning(|| TransportType::UartH4);
                mock.expect_shutdown_hardware().returning(|| ());
                Ok(Box::new(mock) as Box<dyn TransportBackend>)
            }),
        );

        // When: The factory is unregistered.
        let unregister_result = manager.unregister_transport_factory(TransportType::UartH4);
        let acquire_result = manager.acquire_transport(TransportType::UartH4);

        // Then:
        // 1. Unregistering returns true (indicating success).
        // 2. Subsequent acquisitions fail.
        expect_that!(unregister_result, eq(true));
        expect_that!(acquire_result, err(anything()));
        Ok(())
    }

    // --- notify_hal_state_change Tests ---

    #[googletest::test]
    fn test_notify_hal_state_change_propagates_to_active_backends() -> TestResult {
        let rt = tokio::runtime::Runtime::new()?;
        let _guard = rt.enter();
        // Given: A manager with two distinct active transports (UartH4 and VendorStart).
        let mut manager = TransportManagerImpl::new(
            create_test_system(),
            vec![TransportType::UartH4, TransportType::VendorStart],
        );

        let state_tracker_uart = Arc::new(Mutex::new(Vec::new()));
        let factory_state_uart = state_tracker_uart.clone();
        manager.register_transport_factory(
            TransportType::UartH4,
            Arc::new(move |_sys| {
                let mut mock = backend::MockTransportBackend::new();
                mock.expect_transport_type().returning(|| TransportType::UartH4);
                mock.expect_shutdown_hardware().returning(|| ());

                let state_called = factory_state_uart.clone();
                mock.expect_notify_hal_state_change().returning(move |state| {
                    let mut guard = state_called.lock().unwrap();
                    guard.push(state);
                });
                Ok(Box::new(mock) as Box<dyn TransportBackend>)
            }),
        );

        let state_tracker_vendor = Arc::new(Mutex::new(Vec::new()));
        let factory_state_vendor = state_tracker_vendor.clone();
        manager.register_transport_factory(
            TransportType::VendorStart,
            Arc::new(move |_sys| {
                let mut mock = backend::MockTransportBackend::new();
                mock.expect_transport_type().returning(|| TransportType::VendorStart);
                mock.expect_shutdown_hardware().returning(|| ());

                let state_called = factory_state_vendor.clone();
                mock.expect_notify_hal_state_change().returning(move |state| {
                    let mut guard = state_called.lock().unwrap();
                    guard.push(state);
                });
                Ok(Box::new(mock) as Box<dyn TransportBackend>)
            }),
        );

        let uart_transport = manager.acquire_transport(TransportType::UartH4)?;
        let vendor_transport = manager.acquire_transport(TransportType::VendorStart)?;

        // When: notify_hal_state_change is invoked.
        manager.notify_hal_state_change(HalState::Running);

        // Then: Both active backends receive the Ready state update.
        expect_that!(state_tracker_uart.lock().unwrap().as_slice(), eq(&[HalState::Running]));
        expect_that!(state_tracker_vendor.lock().unwrap().as_slice(), eq(&[HalState::Running]));

        drop(uart_transport);
        drop(vendor_transport);
        Ok(())
    }

    #[googletest::test]
    fn test_acquire_transport_root_canal_registered() -> TestResult {
        let rt = tokio::runtime::Runtime::new()?;
        let _guard = rt.enter();

        let factory_called = Arc::new(Mutex::new(false));
        let factory_called_clone = Arc::clone(&factory_called);

        let mut manager =
            TransportManagerImpl::new(create_test_system(), vec![TransportType::RootCanal]);

        manager.register_transport_factory(
            TransportType::RootCanal,
            Arc::new(move |_sys| {
                *factory_called_clone.lock().unwrap() = true;
                let mut mock = backend::MockTransportBackend::new();
                mock.expect_transport_type().returning(|| TransportType::RootCanal);
                mock.expect_shutdown_hardware().returning(|| ());
                Ok(Box::new(mock) as Box<dyn TransportBackend>)
            }),
        );

        let transport = manager.acquire_transport(TransportType::RootCanal)?;
        expect_that!(transport.transport_type(), eq(TransportType::RootCanal));
        expect_that!(*factory_called.lock().unwrap(), eq(true));
        Ok(())
    }
}
