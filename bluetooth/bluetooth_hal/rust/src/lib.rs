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

//! Bluetooth HAL Rust Implementation

pub mod bluetooth_address;
pub mod chip;
pub mod hardware;
pub mod hci;
pub mod packet;
pub mod router;
pub mod system;
pub mod transport;
pub mod types;
pub(crate) mod util;

#[cfg(not(test))]
use std::sync::Mutex;

pub use bluetooth_address::BluetoothAddress;
pub use bluetooth_hal_macros::hal_enum;
pub use chip::{ChipProvisioner, ChipProvisionerFactory, DefaultChipProvisioner};
pub use hci::{BluetoothHci, BluetoothHciCallback, BluetoothHciStatus};
pub use packet::Packet;
pub use router::{HciMonitor, RouterHandle};
pub use system::{Timer, TimerManager, TimerTask};
pub use transport::TransportManager;

#[cfg(not(test))]
static ACTIVE_ROUTER: Mutex<Option<(RouterHandle, router::RouterSystemHandle)>> = Mutex::new(None);

/// Spawns the global router actor in the background if not already started or if terminated.
#[cfg(not(test))]
pub fn start() {
    let mut guard = ACTIVE_ROUTER.lock().unwrap_or_else(|err| err.into_inner());
    if let Some((ref handle, _)) = *guard {
        if !handle.is_closed() {
            return;
        }
    }
    *guard = Some(router::RouterActor::spawn());
}

/// Returns a cloneable `RouterHandle` to the running router actor.
#[cfg(not(test))]
pub fn router() -> RouterHandle {
    start();
    let guard = ACTIVE_ROUTER.lock().unwrap_or_else(|err| err.into_inner());
    guard.as_ref().expect("Active router should be initialized").0.clone()
}

#[cfg(not(test))]
pub(crate) fn system_router() -> router::RouterSystemHandle {
    start();
    let guard = ACTIVE_ROUTER.lock().unwrap_or_else(|err| err.into_inner());
    guard.as_ref().expect("Active router should be initialized").1.clone()
}

/// Sets the global transport manager used by the HCI router actor.
pub async fn set_transport_manager(manager: Box<dyn TransportManager>) {
    system_router().set_transport_manager(manager).await;
}

/// Sets the chip provisioner factory used during hardware initialization.
pub async fn set_chip_provisioner(factory: ChipProvisionerFactory) {
    system_router().set_chip_provisioner(factory).await;
}

/// Initializes the hardware and firmware provisioning state machines.
pub async fn initialize() -> bool {
    system_router().initialize().await
}

/// Initiates a graceful transition through closing states before shutdown.
pub async fn close() {
    system_router().close().await;
}

/// Shuts down the background router actor event loop completely.
pub async fn shutdown() {
    system_router().shutdown().await;
}

// --- Test-Local Isolation Overrides ---

#[cfg(test)]
use std::cell::RefCell;

#[cfg(test)]
thread_local! {
    static TEST_ACTIVE_ROUTER: RefCell<Option<(RouterHandle, router::RouterSystemHandle)>> =
        RefCell::new(None);
}

/// Spawns an isolated test-local router actor in the background if not already started.
#[cfg(test)]
pub fn start() {
    TEST_ACTIVE_ROUTER.with(|cell| {
        let mut opt = cell.borrow_mut();
        if let Some((ref handle, _)) = *opt {
            if !handle.is_closed() {
                return;
            }
        }
        *opt = Some(router::RouterActor::spawn());
    });
}

/// Returns a cloneable thread-local `RouterHandle` for test isolation.
#[cfg(test)]
pub fn router() -> RouterHandle {
    start();
    TEST_ACTIVE_ROUTER.with(|cell| cell.borrow().as_ref().unwrap().0.clone())
}

#[cfg(test)]
pub(crate) fn system_router() -> router::RouterSystemHandle {
    start();
    TEST_ACTIVE_ROUTER.with(|cell| cell.borrow().as_ref().unwrap().1.clone())
}
