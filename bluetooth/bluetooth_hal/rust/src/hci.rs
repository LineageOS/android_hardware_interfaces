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

//! Bluetooth HAL HCI module, equivalent to C++ `BluetoothHci`.

#[cfg(target_os = "android")]
pub mod offload_proxy;

use std::sync::Arc;
use tokio::sync::mpsc;
use tokio::task::JoinHandle;

use crate::hal::HalSystem;
use crate::packet::Packet;
use crate::router::{HciMonitor, RouterHandle, RouterSystemHandle};
use crate::types::{HalState, HciPacketType, PacketSource};

/// Represents status codes returned during HCI initialization.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BluetoothHciStatus {
    Success = 0,
    AlreadyInitialized,
    HardwareInitializeError,
}

/// Callback interface for dispatching stack packets and status events.
#[cfg_attr(test, mockall::automock)]
pub trait BluetoothHciCallback: Send + Sync {
    /// Invoked when HAL hardware initialization finishes or errors.
    fn initialization_complete(&self, status: BluetoothHciStatus);

    /// Invoked upon receiving an HCI event packet directed to the stack.
    fn hci_event_received(&self, packet: Packet);

    /// Invoked upon receiving an ACL data packet directed to the stack.
    fn acl_data_received(&self, packet: Packet);

    /// Invoked upon receiving a SCO data packet directed to the stack.
    fn sco_data_received(&self, packet: Packet);

    /// Invoked upon receiving an ISO data packet directed to the stack.
    fn iso_data_received(&self, packet: Packet);
}

const RESPONSE_CHANNEL_CAPACITY: usize = 1024;

/// Primary client entry point for interacting with the Bluetooth controller.
///
/// Runs as an asynchronous Tokio task monitoring traffic directed to the stack
/// (`MonitorType::Stack`) and dispatches packets to callbacks based on type.
pub struct BluetoothHci {
    #[allow(dead_code)]
    system: Arc<HalSystem>,
    router: RouterHandle,
    router_system: RouterSystemHandle,
    callback: Option<Arc<dyn BluetoothHciCallback>>,
    task_handle: Option<JoinHandle<()>>,
    command_response_sender: Option<mpsc::Sender<Packet>>,
}

impl BluetoothHci {
    /// Creates a new `BluetoothHci` client bound directly to a `HalSystem`, `RouterHandle`, and `RouterSystemHandle`.
    pub(crate) fn new(
        system: Arc<HalSystem>,
        router: RouterHandle,
        router_system: RouterSystemHandle,
    ) -> Self {
        Self {
            system,
            router,
            router_system,
            callback: None,
            task_handle: None,
            command_response_sender: None,
        }
    }

    /// Initializes the HCI client, registers a `Stack` monitor with the router,
    /// and spawns a background Tokio task to dispatch inbound controller packets.
    ///
    /// # Arguments
    /// * `cb` - The shared callback instance receiving stack events and data.
    ///
    /// # Returns
    /// * `true` on successful monitor registration and task startup.
    /// * `false` if initialization failed.
    pub async fn initialize(&mut self, cb: Arc<dyn BluetoothHciCallback>) -> bool {
        if self.callback.is_some() || self.task_handle.is_some() {
            log::error!("BluetoothHci has already been initialized!");
            cb.initialization_complete(BluetoothHciStatus::AlreadyInitialized);
            return true;
        }

        let mut monitor_receiver =
            match self.router.register_monitor(HciMonitor::new_stack_monitor()).await {
                Ok(stack_monitor_receiver) => stack_monitor_receiver,
                Err(e) => {
                    log::error!("Failed to register stack monitor with router: {:?}", e);
                    cb.initialization_complete(BluetoothHciStatus::HardwareInitializeError);
                    return false;
                }
            };

        let mut hal_state_receiver = Some(self.router.subscribe_hal_state());
        let cb_clone = cb.clone();
        let (command_response_sender, mut command_response_receiver) =
            mpsc::channel(RESPONSE_CHANNEL_CAPACITY);

        let handle = tokio::spawn(async move {
            loop {
                tokio::select! {
                    packet_opt = monitor_receiver.recv() => {
                        let Some(packet) = packet_opt else { break; };
                        match packet.get_type() {
                            HciPacketType::Event => cb_clone.hci_event_received(packet),
                            HciPacketType::AclData => cb_clone.acl_data_received(packet),
                            HciPacketType::ScoData => cb_clone.sco_data_received(packet),
                            HciPacketType::IsoData => cb_clone.iso_data_received(packet),
                            other => log::error!("Unexpected packet type to stack: {:?}", other),
                        }
                    }
                    resp_packet_opt = command_response_receiver.recv() => {
                        let Some(resp_packet) = resp_packet_opt else { break; };
                        cb_clone.hci_event_received(resp_packet);
                    }
                    res = async {
                        if let Some(state_receiver) = hal_state_receiver.as_mut() {
                            state_receiver.changed().await
                        } else {
                            std::future::pending().await
                        }
                    } => {
                        if res.is_err() {
                            hal_state_receiver = None;
                        } else if let Some(state) = hal_state_receiver
                            .as_ref()
                            .map(|state_receiver| *state_receiver.borrow())
                        {
                            match state {
                                HalState::Running => {
                                    cb_clone.initialization_complete(BluetoothHciStatus::Success);
                                    hal_state_receiver = None;
                                }
                                HalState::Shutdown => {
                                    cb_clone.initialization_complete(
                                        BluetoothHciStatus::HardwareInitializeError,
                                    );
                                    hal_state_receiver = None;
                                }
                                _ => {}
                            }
                        }
                    }
                    else => break,
                }
            }
            log::debug!("BluetoothHci background monitor task terminated");
        });

        self.callback = Some(cb);
        self.task_handle = Some(handle);
        self.command_response_sender = Some(command_response_sender);

        if *self.router.subscribe_hal_state().borrow() != HalState::Running {
            if !self.router_system.initialize().await {
                log::error!("Failed to initialize HciRouter system!");
                if let Some(h) = self.task_handle.take() {
                    h.abort();
                }
                self.callback = None;
                self.command_response_sender = None;
                return false;
            }
        }

        true
    }

    /// Sends an HCI command packet to the controller and routes the response event to callback.
    pub async fn send_hci_command(&self, packet: Packet) -> bool {
        packet.set_source(PacketSource::Stack);
        match self.router.send_command(packet).await {
            Ok(command_response_receiver) => {
                if let Some(sender) = &self.command_response_sender {
                    let sender_clone = sender.clone();
                    tokio::spawn(async move {
                        if let Ok(resp_packet) = command_response_receiver.await {
                            let _ = sender_clone.send(resp_packet).await;
                        }
                    });
                } else {
                    log::warn!(
                        "send_hci_command called without active command_response_sender; \nresponse event will not be delivered to stack callback"
                    );
                }
                true
            }
            Err(e) => {
                log::error!("Failed to send HCI command via router: {:?}", e);
                false
            }
        }
    }

    /// Sends an ACL data packet to the controller via the router.
    pub async fn send_acl_data(&self, packet: Packet) -> bool {
        self.send_data_to_controller(packet).await
    }

    /// Sends a SCO data packet to the controller via the router.
    pub async fn send_sco_data(&self, packet: Packet) -> bool {
        self.send_data_to_controller(packet).await
    }

    /// Sends an ISO data packet to the controller via the router.
    pub async fn send_iso_data(&self, packet: Packet) -> bool {
        self.send_data_to_controller(packet).await
    }

    /// Closes the HCI client and stops the background monitoring task.
    pub async fn close(&mut self) -> bool {
        log::info!("Closing BluetoothHci client");
        if let Some(handle) = self.task_handle.take() {
            handle.abort();
        }
        self.callback = None;
        self.command_response_sender = None;
        self.router_system.close().await;
        true
    }

    /// Handles emergency service termination by tearing down active monitoring.
    pub async fn handle_service_died(&mut self) {
        log::error!("Bluetooth service died! Initiating teardown.");
        if self.task_handle.is_none() {
            log::error!("handle_service_died called but task_handle is None");
            return;
        }
        let _ = self.close().await;
    }

    async fn send_data_to_controller(&self, packet: Packet) -> bool {
        packet.set_source(PacketSource::Stack);
        self.router.send(packet).await
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::transport::backend::MockTransportBackend;
    use crate::transport::{ActiveTransport, MockTransportManager, TransportError, TransportType};
    use futures::stream::BoxStream;
    use std::sync::Mutex;
    use tokio::time::{self, Duration};

    fn create_test_hci() -> (BluetoothHci, RouterHandle, RouterSystemHandle) {
        let system = Arc::new(HalSystem::new().unwrap());
        let (router, router_system) = crate::router::RouterActor::spawn(system.clone());
        let hci = BluetoothHci::new(system, router.clone(), router_system.clone());
        (hci, router, router_system)
    }

    async fn setup_mock_transport_for_hci()
    -> (BluetoothHci, RouterSystemHandle, mpsc::Sender<Result<Packet, TransportError>>) {
        let (read_sender, read_receiver) = mpsc::channel::<Result<Packet, TransportError>>(128);
        let stream = tokio_stream::wrappers::ReceiverStream::new(read_receiver);
        let boxed_stream: BoxStream<'static, Result<Packet, TransportError>> = Box::pin(stream);
        let inbound_stream = Mutex::new(Some(boxed_stream));

        let mut mock_backend = MockTransportBackend::new();
        mock_backend.expect_transport_type().returning(|| TransportType::UartH4);
        mock_backend.expect_shutdown_hardware().returning(|| ());
        mock_backend.expect_notify_hal_state_change().returning(|_| ());
        mock_backend.expect_read().returning(move || {
            if let Some(stream) = inbound_stream.lock().unwrap().take() {
                stream
            } else {
                Box::pin(futures::stream::empty())
            }
        });
        mock_backend.expect_write().returning(|_| Box::pin(async { Ok(()) }));
        let test_system = Arc::new(HalSystem::new().unwrap());
        let active_transport = ActiveTransport::new(test_system.clone(), Arc::new(mock_backend));

        let mut mock_manager = MockTransportManager::new();
        mock_manager.expect_acquire_transport().returning(move |_| Ok(active_transport.clone()));
        mock_manager.expect_notify_hal_state_change().returning(|_| ());

        let (router, router_system) = crate::router::RouterActor::spawn(test_system.clone());
        router_system.set_transport_manager(Box::new(mock_manager)).await;
        router_system.initialize().await;
        let hci = BluetoothHci::new(test_system, router, router_system.clone());
        (hci, router_system, read_sender)
    }

    #[tokio::test]
    async fn test_initialize_already_initialized() {
        let (mut hci, _, _) = create_test_hci();
        let mut mock_cb = MockBluetoothHciCallback::new();

        mock_cb
            .expect_initialization_complete()
            .with(mockall::predicate::eq(BluetoothHciStatus::AlreadyInitialized))
            .times(1)
            .return_const(());

        let cb: Arc<dyn BluetoothHciCallback> = Arc::new(mock_cb);

        hci.callback = Some(cb.clone());
        assert!(hci.initialize(cb).await);
    }

    #[tokio::test]
    async fn test_handle_service_died_without_task_handle() {
        let (mut hci, _, _) = create_test_hci();
        hci.handle_service_died().await;
        assert!(hci.task_handle.is_none());
    }

    #[tokio::test]
    async fn test_close_resets_client_state() {
        let (mut hci, _, _) = create_test_hci();
        assert!(hci.close().await);
        assert!(hci.callback.is_none());
        assert!(hci.task_handle.is_none());
        assert!(hci.command_response_sender.is_none());
    }

    #[tokio::test]
    async fn test_send_hci_command_when_shutdown_returns_false() {
        let (hci, _, _) = create_test_hci();
        let command = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        assert_eq!(hci.send_hci_command(command).await, false);
    }

    #[tokio::test]
    async fn test_packet_dispatch_to_right_callbacks() {
        let (mut hci, _router_system, read_sender) = setup_mock_transport_for_hci().await;
        let mut mock_cb = MockBluetoothHciCallback::new();

        mock_cb
            .expect_initialization_complete()
            .with(mockall::predicate::eq(BluetoothHciStatus::Success))
            .times(1)
            .return_const(());

        let (event_sender, mut event_receiver) = mpsc::channel(1);
        let (acl_sender, mut acl_receiver) = mpsc::channel(1);
        let (sco_sender, mut sco_receiver) = mpsc::channel(1);
        let (iso_sender, mut iso_receiver) = mpsc::channel(1);

        mock_cb.expect_hci_event_received().times(1).returning(move |p| {
            let _ = event_sender.try_send(p);
        });
        mock_cb.expect_acl_data_received().times(1).returning(move |p| {
            let _ = acl_sender.try_send(p);
        });
        mock_cb.expect_sco_data_received().times(1).returning(move |p| {
            let _ = sco_sender.try_send(p);
        });
        mock_cb.expect_iso_data_received().times(1).returning(move |p| {
            let _ = iso_sender.try_send(p);
        });

        assert!(hci.initialize(Arc::new(mock_cb)).await);

        // Inject Event packet (type 0x04)
        let event_packet = Packet::try_from(vec![0x04, 0xff, 0x01, 0x12]).unwrap();
        read_sender.send(Ok(event_packet.clone())).await.unwrap();
        let recvd_event = time::timeout(Duration::from_secs(1), event_receiver.recv())
            .await
            .expect("timed out waiting for hci_event_received")
            .unwrap();
        assert_eq!(recvd_event.get_type(), HciPacketType::Event);

        // Inject ACL Data packet (type 0x02)
        let acl_packet = Packet::try_from(vec![0x02, 0x01, 0x00, 0x02, 0x11, 0x22]).unwrap();
        read_sender.send(Ok(acl_packet.clone())).await.unwrap();
        let recvd_acl = time::timeout(Duration::from_secs(1), acl_receiver.recv())
            .await
            .expect("timed out waiting for acl_data_received")
            .unwrap();
        assert_eq!(recvd_acl.get_type(), HciPacketType::AclData);

        // Inject SCO Data packet (type 0x03)
        let sco_packet = Packet::try_from(vec![0x03, 0x01, 0x00, 0x01, 0x33]).unwrap();
        read_sender.send(Ok(sco_packet.clone())).await.unwrap();
        let recvd_sco = time::timeout(Duration::from_secs(1), sco_receiver.recv())
            .await
            .expect("timed out waiting for sco_data_received")
            .unwrap();
        assert_eq!(recvd_sco.get_type(), HciPacketType::ScoData);

        // Inject ISO Data packet (type 0x05)
        let iso_packet = Packet::try_from(vec![0x05, 0x01, 0x00, 0x02, 0x44, 0x55]).unwrap();
        read_sender.send(Ok(iso_packet.clone())).await.unwrap();
        let recvd_iso = time::timeout(Duration::from_secs(1), iso_receiver.recv())
            .await
            .expect("timed out waiting for iso_data_received")
            .unwrap();
        assert_eq!(recvd_iso.get_type(), HciPacketType::IsoData);

        hci.close().await;
    }

    #[tokio::test]
    async fn test_send_hci_command_routes_response_to_hci_event_received() {
        let (mut hci, _router_system, read_sender) = setup_mock_transport_for_hci().await;
        let mut mock_cb = MockBluetoothHciCallback::new();

        mock_cb
            .expect_initialization_complete()
            .with(mockall::predicate::eq(BluetoothHciStatus::Success))
            .times(1)
            .return_const(());

        let (event_sender, mut event_receiver) = mpsc::channel(1);
        mock_cb.expect_hci_event_received().times(1).returning(move |p| {
            let _ = event_sender.try_send(p);
        });

        assert!(hci.initialize(Arc::new(mock_cb)).await);

        let command_packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        assert!(hci.send_hci_command(command_packet).await);

        // Inject controller Command Complete response event (type 0x04) for opcode 0x0c03
        let resp_packet = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        read_sender.send(Ok(resp_packet)).await.unwrap();

        let recvd = time::timeout(Duration::from_secs(1), event_receiver.recv())
            .await
            .expect("timed out waiting for command response event")
            .unwrap();
        assert_eq!(recvd.get_type(), HciPacketType::Event);

        hci.close().await;
    }

    #[tokio::test]
    async fn test_initialization_complete_triggered_only_once() {
        let (mut hci, router_system, _read_sender) = setup_mock_transport_for_hci().await;
        let mut mock_cb = MockBluetoothHciCallback::new();

        let (init_sender, mut init_receiver) = mpsc::channel(1);
        mock_cb.expect_initialization_complete().times(1).returning(move |status| {
            let _ = init_sender.try_send(status);
        });

        assert!(hci.initialize(Arc::new(mock_cb)).await);

        let status = time::timeout(Duration::from_secs(1), init_receiver.recv())
            .await
            .expect("timed out waiting for initialization_complete")
            .unwrap();
        assert_eq!(status, BluetoothHciStatus::Success);

        // Force a state change on the router to verify receiver was dropped after one callback
        router_system.transition_state(HalState::Shutdown).await;
        // Yield runtime to allow any potential unwanted select loops to execute
        tokio::task::yield_now().await;
        tokio::task::yield_now().await;

        hci.close().await;
    }
}
