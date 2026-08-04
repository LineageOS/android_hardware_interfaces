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

//! HciHal proxy wrapper for Bluetooth HAL integration with bluetooth_offload_hal.

use std::sync::Arc;
use tokio::sync::Mutex;

use bluetooth_offload_hal::{HciHal, HciHalStatus, HciProxyCallbacks};

use crate::hci::{BluetoothHci, BluetoothHciCallback, BluetoothHciStatus};
use crate::packet::Packet;

impl From<BluetoothHciStatus> for HciHalStatus {
    fn from(status: BluetoothHciStatus) -> Self {
        match status {
            BluetoothHciStatus::Success => HciHalStatus::Success,
            BluetoothHciStatus::AlreadyInitialized => HciHalStatus::AlreadyInitialized,
            BluetoothHciStatus::HardwareInitializeError => {
                HciHalStatus::HardwareInitializationError
            }
        }
    }
}

/// Callback bridge forwarding BluetoothHciCallback events to HciProxyCallbacks.
pub struct OffloadHciCallbackBridge {
    proxy_callbacks: HciProxyCallbacks,
}

impl OffloadHciCallbackBridge {
    /// Creates a new `OffloadHciCallbackBridge`.
    pub fn new(proxy_callbacks: HciProxyCallbacks) -> Self {
        Self { proxy_callbacks }
    }
}

impl BluetoothHciCallback for OffloadHciCallbackBridge {
    fn initialization_complete(&self, status: BluetoothHciStatus) {
        self.proxy_callbacks.initialization_complete(status.into());
    }

    fn hci_event_received(&self, packet: Packet) {
        self.proxy_callbacks.event_received(packet.get_payload());
    }

    fn acl_data_received(&self, packet: Packet) {
        self.proxy_callbacks.acl_received(packet.get_payload());
    }

    fn sco_data_received(&self, packet: Packet) {
        self.proxy_callbacks.sco_received(packet.get_payload());
    }

    fn iso_data_received(&self, packet: Packet) {
        self.proxy_callbacks.iso_received(packet.get_payload());
    }
}

/// HAL Proxy implementing `bluetooth_offload_hal::HciHal` bound to `BluetoothHci`.
#[derive(Clone)]
pub struct OffloadHciProxy {
    hci_client: Arc<Mutex<Option<BluetoothHci>>>,
}

impl OffloadHciProxy {
    /// Creates a new `OffloadHciProxy` bound directly to a `BluetoothHci` client.
    pub fn new(hci: BluetoothHci) -> Self {
        Self { hci_client: Arc::new(Mutex::new(Some(hci))) }
    }
}

impl HciHal for OffloadHciProxy {
    fn initialize(&self, callbacks: HciProxyCallbacks) {
        let hci_client = Arc::clone(&self.hci_client);

        tokio::spawn(async move {
            let mut hci_lock = hci_client.lock().await;
            let Some(hci_ref) = hci_lock.as_mut() else {
                callbacks.initialization_complete(HciHalStatus::Unknown);
                return;
            };

            let bridge: Arc<dyn BluetoothHciCallback> =
                Arc::new(OffloadHciCallbackBridge::new(callbacks));
            if !hci_ref.initialize(bridge).await {
                log::error!("OffloadHciProxy: Failed to initialize BluetoothHci!");
            }
        });
    }

    fn send_command(&self, data: &[u8]) {
        let Ok(packet) = Packet::try_from(data.to_vec()) else {
            log::error!("OffloadHciProxy: Invalid HCI command packet data");
            return;
        };
        let hci_client = Arc::clone(&self.hci_client);
        tokio::spawn(async move {
            let hci_lock = hci_client.lock().await;
            let Some(hci_ref) = hci_lock.as_ref() else {
                log::error!("OffloadHciProxy: BluetoothHci client uninitialized");
                return;
            };
            hci_ref.send_hci_command(packet).await;
        });
    }

    fn send_acl(&self, data: &[u8]) {
        let Ok(packet) = Packet::try_from(data.to_vec()) else {
            log::error!("OffloadHciProxy: Invalid ACL packet data");
            return;
        };
        let hci_client = Arc::clone(&self.hci_client);
        tokio::spawn(async move {
            let hci_lock = hci_client.lock().await;
            let Some(hci_ref) = hci_lock.as_ref() else {
                log::error!("OffloadHciProxy: BluetoothHci client uninitialized");
                return;
            };
            hci_ref.send_acl_data(packet).await;
        });
    }

    fn send_sco(&self, data: &[u8]) {
        let Ok(packet) = Packet::try_from(data.to_vec()) else {
            log::error!("OffloadHciProxy: Invalid SCO packet data");
            return;
        };
        let hci_client = Arc::clone(&self.hci_client);
        tokio::spawn(async move {
            let hci_lock = hci_client.lock().await;
            let Some(hci_ref) = hci_lock.as_ref() else {
                log::error!("OffloadHciProxy: BluetoothHci client uninitialized");
                return;
            };
            hci_ref.send_sco_data(packet).await;
        });
    }

    fn send_iso(&self, data: &[u8]) {
        let Ok(packet) = Packet::try_from(data.to_vec()) else {
            log::error!("OffloadHciProxy: Invalid ISO packet data");
            return;
        };
        let hci_client = Arc::clone(&self.hci_client);
        tokio::spawn(async move {
            let hci_lock = hci_client.lock().await;
            let Some(hci_ref) = hci_lock.as_ref() else {
                log::error!("OffloadHciProxy: BluetoothHci client uninitialized");
                return;
            };
            hci_ref.send_iso_data(packet).await;
        });
    }

    fn close(&self) {
        let hci_client = Arc::clone(&self.hci_client);
        tokio::spawn(async move {
            let mut hci_lock = hci_client.lock().await;
            if let Some(ref mut hci_ref) = *hci_lock {
                hci_ref.close().await;
            }
            *hci_lock = None;
        });
    }

    fn client_died(&self) {
        let hci_client = Arc::clone(&self.hci_client);
        tokio::spawn(async move {
            let mut hci_lock = hci_client.lock().await;
            if let Some(ref mut hci_ref) = *hci_lock {
                hci_ref.handle_service_died().await;
            }
            *hci_lock = None;
        });
    }
}
