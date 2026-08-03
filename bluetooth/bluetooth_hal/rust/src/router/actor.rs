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

//! RouterActor asynchronous event loop, self-cleaning monitor registry, and state broadcasting.

use crate::chip::{ChipProvisioner, ChipProvisionerFactory, DefaultChipProvisioner};
use crate::hal::HalSystem;
use crate::packet::Packet;
use crate::router::command_queue::HciCommandQueue;
use crate::router::handle::{RouterHandle, RouterTask};
use crate::router::monitor::HciMonitor;
use crate::router::system::{RouterSystemHandle, RouterSystemTask};
use crate::transport::{
    ActiveTransport, TransportError, TransportManager, TransportManagerImpl, TransportType,
};
use crate::types::{HalState, MonitorMode, PacketDestination, PacketSource};
use futures::stream::{BoxStream, SelectAll, StreamExt};
use std::collections::HashMap;
use std::sync::Arc;
use tokio::sync::{mpsc, oneshot, watch};

/// Default capacity for bounded mpsc communication channels in the router actor.
const DEFAULT_CHANNEL_CAPACITY: usize = 1024;

struct ActiveMonitor {
    monitor: HciMonitor,
    monitor_sender: mpsc::Sender<Packet>,
}

pub struct RouterActor {
    system: Arc<HalSystem>,
    router_task_receiver: mpsc::Receiver<RouterTask>,
    router_sys_receiver: mpsc::Receiver<RouterSystemTask>,
    transports: HashMap<TransportType, ActiveTransport>,
    inbound_streams: SelectAll<BoxStream<'static, Result<Packet, TransportError>>>,
    transport_manager: Option<Box<dyn TransportManager>>,
    command_queue: HciCommandQueue,
    hal_state: HalState,
    hal_state_sender: watch::Sender<HalState>,
    interceptors: Vec<ActiveMonitor>,
    monitors: Vec<ActiveMonitor>,
    stack_monitor: Option<ActiveMonitor>,
    provisioner_factory: Option<ChipProvisionerFactory>,
    provisioner: Option<Arc<dyn ChipProvisioner>>,
    weak_router_task_sender: mpsc::WeakSender<RouterTask>,
    weak_router_sys_sender: mpsc::WeakSender<RouterSystemTask>,
}

impl RouterActor {
    /// Spawns a background `RouterActor` event loop onto the async runtime and returns a
    /// cloneable pair of `RouterHandle` and `RouterSystemHandle` for communicating with it.
    pub(crate) fn spawn(system: Arc<HalSystem>) -> (RouterHandle, RouterSystemHandle) {
        let (task_sender, task_receiver) = mpsc::channel(DEFAULT_CHANNEL_CAPACITY);
        let (sys_sender, sys_receiver) = mpsc::channel(DEFAULT_CHANNEL_CAPACITY);
        let (hal_state_sender, hal_state_receiver) = watch::channel(HalState::Shutdown);
        let sys_handle = RouterSystemHandle::new(sys_sender.clone());
        let handle = RouterHandle::new(task_sender.clone(), hal_state_receiver);

        let mut actor = Self {
            system,
            router_task_receiver: task_receiver,
            router_sys_receiver: sys_receiver,
            transports: HashMap::new(),
            inbound_streams: SelectAll::new(),
            transport_manager: None,
            command_queue: HciCommandQueue::new(),
            hal_state: HalState::Shutdown,
            hal_state_sender,
            interceptors: Vec::new(),
            monitors: Vec::new(),
            stack_monitor: None,
            provisioner_factory: None,
            provisioner: None,
            weak_router_task_sender: task_sender.downgrade(),
            weak_router_sys_sender: sys_sender.downgrade(),
        };

        tokio::spawn(async move { actor.run().await });
        (handle, sys_handle)
    }

    async fn run(&mut self) {
        loop {
            tokio::select! {
                Some(task) = self.router_task_receiver.recv() => {
                    match task {
                        RouterTask::SendPacket(packet, send_ack_sender) => {
                            let result = self.handle_send_packet(packet).await;
                            if let Err(unsupported) = send_ack_sender.send(result) {
                                log::trace!("Ack receiver dropped for RouterTask::SendPacket ({:?})", unsupported);
                            }
                        }
                        RouterTask::SendPacketToStack(packet, send_ack_sender) => {
                            let result = self.handle_send_packet_to_stack(packet);
                            let _ = send_ack_sender.send(result);
                        }
                        RouterTask::SendCommand(packet, command_response_sender, ack_sender) => {
                            let result = self
                                .handle_send_command(packet, command_response_sender)
                                .await;
                            let _ = ack_sender.send(result);
                        }
                        RouterTask::SendCommandNoAck(packet, command_ack_sender) => {
                            let result = self.handle_send_command_no_ack(packet).await;
                            let _ = command_ack_sender.send(result);
                        }
                        RouterTask::RegisterMonitor(monitor, monitor_stream_sender) => {
                            self.handle_register_monitor(monitor, monitor_stream_sender);
                        }
                    }
                }
                Some(sys_task) = self.router_sys_receiver.recv() => {
                    match sys_task {
                        RouterSystemTask::Initialize(init_response_sender) => {
                            self.handle_initialize(init_response_sender).await;
                        }
                        RouterSystemTask::TransitionState(new_state, ack_sender) => {
                            self.handle_transition_state(new_state).await;
                            let _ = ack_sender.send(());
                        }
                        RouterSystemTask::Close(close_response_sender) => {
                            self.handle_close().await;
                            let _ = close_response_sender.send(());
                            if self.hal_state == HalState::Shutdown {
                                break;
                            }
                        }
                        RouterSystemTask::Shutdown(shutdown_response_sender) => {
                            self.handle_shutdown().await;
                            let _ = shutdown_response_sender.send(());
                            break;
                        }
                        RouterSystemTask::SetTransportManager(manager) => {
                            self.handle_set_transport_manager(manager);
                        }
                        RouterSystemTask::SetChipProvisioner(factory) => {
                            self.handle_set_chip_provisioner(factory);
                        }
                    }
                }
                Some(transport_result) = self.inbound_streams.next(),
                if !self.inbound_streams.is_empty() =>
                {
                    match transport_result {
                        Ok(packet) => self.on_packet_ready(packet).await,
                        Err(e) => {
                            log::error!("Transport read error encountered: {:?}", e);
                        }
                    }
                }
                else => break,
            }
        }
    }

    async fn write_to_transport(&mut self, packet: Packet) -> bool {
        if let Some(transport) = self.acquire_transport(packet.get_transport()) {
            transport.write(packet).await.is_ok()
        } else {
            false
        }
    }

    async fn handle_send_packet(&mut self, packet: Packet) -> bool {
        if self.hal_state == HalState::Shutdown {
            return false;
        }
        packet.set_destination(PacketDestination::Controller);
        if self.dispatch_packet_to_clients(&packet) == MonitorMode::Intercept {
            return true;
        }
        self.write_to_transport(packet).await
    }

    async fn handle_send_command(
        &mut self,
        packet: Packet,
        command_response_sender: oneshot::Sender<Packet>,
    ) -> bool {
        if self.hal_state == HalState::Shutdown {
            return false;
        }
        packet.set_destination(PacketDestination::Controller);
        if self.dispatch_packet_to_clients(&packet) == MonitorMode::Intercept {
            return true;
        }

        let opcode = match packet.get_hci_command_opcode() {
            Some(op) => op,
            None => return false,
        };

        if self.command_queue.is_busy() {
            log::debug!("Command queue busy; queuing opcode 0x{:04X}", opcode);
            self.command_queue.push(opcode, Some(packet), command_response_sender);
            return true;
        }

        self.command_queue.push(opcode, None, command_response_sender);

        if !self.write_to_transport(packet).await {
            log::error!("Failed to write HCI command (opcode 0x{:04X}) to transport", opcode);
            // Remove the queued command so the client's oneshot channel closes immediately
            // instead of hanging.
            if self.command_queue.remove_by_opcode(opcode).is_none() {
                log::error!(
                    "Failed to remove opcode 0x{:04X} from command queue after transport write failure",
                    opcode
                );
            }
            return false;
        }
        true
    }

    async fn handle_send_command_no_ack(&mut self, packet: Packet) -> bool {
        if self.hal_state == HalState::Shutdown {
            return false;
        }
        packet.set_destination(PacketDestination::Controller);
        if self.dispatch_packet_to_clients(&packet) == MonitorMode::Intercept {
            return true;
        }
        self.write_to_transport(packet).await
    }

    fn acquire_transport(&mut self, transport_type: TransportType) -> Option<ActiveTransport> {
        if let Some(transport) = self.transports.get(&transport_type) {
            return Some(transport.clone());
        }
        if self.init_transport_stream(transport_type) {
            self.transports.get(&transport_type).cloned()
        } else {
            None
        }
    }

    fn init_transport_stream(&mut self, transport_type: TransportType) -> bool {
        if self.transport_manager.is_none() {
            self.transport_manager = Some(Box::new(TransportManagerImpl::new(
                Arc::clone(&self.system),
                vec![TransportType::UartH4, TransportType::Default],
            )));
        }
        if let Some(manager) = self.transport_manager.as_mut() {
            match manager.acquire_transport(transport_type) {
                Ok(transport) => {
                    self.inbound_streams.push(transport.read());
                    self.transports.insert(transport_type, transport);
                    true
                }
                Err(e) => {
                    log::error!("Failed to acquire transport {:?}: {:?}", transport_type, e);
                    false
                }
            }
        } else {
            false
        }
    }

    fn handle_set_transport_manager(&mut self, manager: Box<dyn TransportManager>) {
        if self.transport_manager.is_some() {
            log::warn!("Transport manager has already been set or defaulted.");
            return;
        }
        self.transport_manager = Some(manager);
        let _ = self.init_transport_stream(TransportType::Default);
    }

    fn handle_register_monitor(
        &mut self,
        monitor: HciMonitor,
        monitor_stream_sender: oneshot::Sender<mpsc::Receiver<Packet>>,
    ) {
        let (monitor_packet_sender, monitor_packet_receiver) =
            mpsc::channel(DEFAULT_CHANNEL_CAPACITY);
        let active = ActiveMonitor { monitor, monitor_sender: monitor_packet_sender };
        match active.monitor.mode() {
            MonitorMode::Intercept => self.interceptors.push(active),
            MonitorMode::Stack => self.stack_monitor = Some(active),
            _ => self.monitors.push(active),
        }
        let _ = monitor_stream_sender.send(monitor_packet_receiver);
    }

    fn handle_set_chip_provisioner(&mut self, factory: ChipProvisionerFactory) {
        if self.provisioner_factory.is_some() || self.provisioner.is_some() {
            log::warn!("Chip provisioner factory has already been registered or defaulted.");
            return;
        }
        self.provisioner_factory = Some(factory);
    }

    async fn handle_initialize(&mut self, init_response_sender: oneshot::Sender<bool>) {
        match self.hal_state {
            HalState::Running | HalState::Closing => {
                log::warn!("Router has already initialized or is currently closing!");
                let _ = init_response_sender.send(false);
                return;
            }
            HalState::BtChipReady => {
                // TODO: Support Accelerated BT ON: when initializing from BtChipReady, trigger
                // provisioner reset_firmware instead of full firmware download.
                log::warn!("Router is already initializing!");
                let _ = init_response_sender.send(true);
                return;
            }
            HalState::Shutdown => {
                // Initial startup from shutdown state
            }
            _ => {
                log::warn!("Router is already initializing!");
                let _ = init_response_sender.send(true);
                return;
            }
        }

        // 1. Initialize Default transport stream if no transports are currently acquired
        if self.transports.is_empty() && !self.init_transport_stream(TransportType::Default) {
            let _ = init_response_sender.send(false);
            return;
        }

        // 2. Ensure provisioner exists before starting firmware download task
        if self.provisioner.is_none() {
            let prov: Arc<dyn ChipProvisioner> = match &self.provisioner_factory {
                Some(factory) => factory(),
                None => Arc::new(DefaultChipProvisioner::new()),
            };
            self.provisioner = Some(prov);
        }
        let Some(provisioner) = self.provisioner.as_ref().map(Arc::clone) else {
            log::error!("Provisioner unexpectedly None during initialization");
            let _ = init_response_sender.send(false);
            return;
        };

        // 3. Launch staged firmware provisioning sequence in background task
        if let Some(sys_sender) = self.weak_router_sys_sender.upgrade() {
            let system = Arc::clone(&self.system);
            let weak_task_sender = self.weak_router_task_sender.clone();
            let hal_state_sender = self.hal_state_sender.clone();

            tokio::spawn(async move {
                let transition = |state: HalState| {
                    let sender = sys_sender.clone();
                    async move {
                        let (state_transition_ack_sender, state_transition_ack_receiver) =
                            oneshot::channel();
                        if sender
                            .send(RouterSystemTask::TransitionState(
                                state,
                                state_transition_ack_sender,
                            ))
                            .await
                            .is_ok()
                        {
                            let _ = state_transition_ack_receiver.await;
                        }
                    }
                };

                transition(HalState::Init).await;
                if let Some(task_sender) = weak_task_sender.upgrade() {
                    let handle = RouterHandle::new(task_sender, hal_state_sender.subscribe());
                    provisioner.initialize(&system, &handle);
                }

                transition(HalState::PreFirmwareDownload).await;
                if !provisioner.pre_firmware_download().await {
                    log::error!("pre_firmware_download failed; shutting down HAL.");
                    transition(HalState::Shutdown).await;
                    let _ = init_response_sender.send(false);
                    return;
                }

                transition(HalState::FirmwareDownloading).await;
                if !provisioner.firmware_downloading().await {
                    log::error!("firmware_downloading failed; shutting down HAL.");
                    transition(HalState::Shutdown).await;
                    let _ = init_response_sender.send(false);
                    return;
                }

                transition(HalState::FirmwareDownloadCompleted).await;
                if !provisioner.firmware_download_completed().await {
                    log::error!("firmware_download_completed failed; shutting down HAL.");
                    transition(HalState::Shutdown).await;
                    let _ = init_response_sender.send(false);
                    return;
                }

                transition(HalState::FirmwareReady).await;
                if !provisioner.firmware_ready().await {
                    log::error!("firmware_ready failed; shutting down HAL.");
                    transition(HalState::Shutdown).await;
                    let _ = init_response_sender.send(false);
                    return;
                }

                transition(HalState::BtChipReady).await;
                if !provisioner.bt_chip_ready().await {
                    log::error!("bt_chip_ready failed; shutting down HAL.");
                    transition(HalState::Shutdown).await;
                    let _ = init_response_sender.send(false);
                    return;
                }

                let _ = init_response_sender.send(true);
            });
        } else {
            let _ = init_response_sender.send(false);
        }
    }

    /*
     * HAL Lifecycle State Machine
     *
     * The state machine starts in Shutdown and initializes when the HAL service starts.
     * It transitions between BtChipReady and Closing when Bluetooth is toggled on and off.
     * The state machine stays in BtChipReady if the controller is fully ready, including when
     * Bluetooth is off with Accelerated BT ON enabled.
     *
     * All states can switch to the Shutdown state at any time for error handling.
     *
     *                         ╔═══╗
     *                         ║   v
     *          ╔═══════════ Shutdown  <═════════════╦═════════════╦══════════╗
     *          ║               ^                    ║             ║          ║
     *          v               ║                    ║             ║          ║
     *         Init ════════════╣             BtChipReady <══ Closing  <══ Running
     *          ║               ║                  ^ ║                        ^
     *          v               ║                  ║ ║                        ║
     *  PreFirmwareDownload═════║                  ║ ╚════════════════════════╝
     *          ║               ║                  ║
     *          v               ║                  ║
     *  FirmwareDownloading═════╬══════════ FirmwareReady
     *          ║               ║                  ^
     *          ║               ║                  ║
     *          ╚══> FirmwareDownloadCompleted ════╝
     */
    fn is_valid_hal_state_transition(current: HalState, next: HalState) -> bool {
        // Any state can transition to Shutdown for cleanup and error recovery.
        if next == HalState::Shutdown {
            return true;
        }

        match current {
            HalState::Shutdown => next == HalState::Init,
            HalState::Init => next == HalState::PreFirmwareDownload,
            HalState::PreFirmwareDownload => next == HalState::FirmwareDownloading,
            HalState::FirmwareDownloading => next == HalState::FirmwareDownloadCompleted,
            HalState::FirmwareDownloadCompleted => next == HalState::FirmwareReady,
            HalState::FirmwareReady => next == HalState::BtChipReady,
            HalState::BtChipReady => next == HalState::Running,
            HalState::Running => next == HalState::Closing,
            HalState::Closing => next == HalState::BtChipReady,
        }
    }

    async fn handle_transition_state(&mut self, new_state: HalState) {
        if self.hal_state == HalState::Shutdown
            && new_state != HalState::Init
            && new_state != HalState::Shutdown
        {
            log::warn!("Ignoring state update {:?} while HAL is in Shutdown state.", new_state);
            return;
        }

        if !Self::is_valid_hal_state_transition(self.hal_state, new_state) {
            log::error!(
                "Invalid Bluetooth HAL state transition: {:?} -> {:?}",
                self.hal_state,
                new_state
            );
            return;
        }

        let old_state = self.hal_state;
        self.hal_state = new_state;
        log::info!("HAL State Transition: {:?} => {:?}", old_state, new_state);
        if let Err(err) = self.hal_state_sender.send(new_state) {
            log::trace!(
                "No active receivers listening for hal_state_sender change ({:?}): {:?}",
                new_state,
                err
            );
        }
        if let Some(manager) = &self.transport_manager {
            manager.notify_hal_state_change(new_state);
        }

        match new_state {
            HalState::Shutdown => {
                // TODO: VndSnoopLogger stop recording upon Shutdown
            }
            HalState::Init => {
                // TODO: VndSnoopLogger start new recording upon Init
            }
            HalState::PreFirmwareDownload => {}
            HalState::FirmwareDownloading => {}
            HalState::FirmwareDownloadCompleted => {}
            HalState::FirmwareReady => {}
            HalState::BtChipReady => {
                // TODO: Support Accelerated BT ON checks and transition behavior from Closing.
                // When coming from FirmwareReady, automatically post a task to switch to Running.
                if old_state == HalState::FirmwareReady {
                    let router_sys_sender = self
                        .weak_router_sys_sender
                        .upgrade()
                        .expect("router_sys_sender missing during Running transition");
                    // We intentionally ignore the receiver to prevent self-deadlock in the
                    // actor's own event loop.
                    let (running_transition_ack_sender, _) = oneshot::channel();
                    if let Err(err) = router_sys_sender.try_send(RouterSystemTask::TransitionState(
                        HalState::Running,
                        running_transition_ack_sender,
                    )) {
                        panic!(
                            "Failed to send TransitionState(Running) task to RouterActor: {:?}",
                            err
                        );
                    }
                }
            }
            HalState::Running => {
                // TODO: VndSnoopLogger start new recording upon Running
                // TODO: Initialize Thread dispatcher handler if enabled & Accelerated BT ON disabled
            }
            HalState::Closing => {}
        }
    }

    async fn handle_close(&mut self) {
        if self.hal_state == HalState::Running {
            self.handle_transition_state(HalState::Closing).await;
            // TODO: When Accelerated BT ON is supported, call provisioner.reset_firmware()
            // in a background task and return early instead of calling handle_shutdown().
        }
        self.handle_shutdown().await;
    }

    async fn handle_shutdown(&mut self) {
        if self.hal_state == HalState::Shutdown {
            log::warn!("Shutdown called when router is already in Shutdown state.");
            return;
        }
        if let Some(provisioner) = self.provisioner.take() {
            provisioner.stop();
        }
        self.handle_transition_state(HalState::Shutdown).await;
        self.interceptors.clear();
        self.monitors.clear();
        self.stack_monitor = None;
        self.command_queue = HciCommandQueue::new();
        self.transports.clear();
        self.inbound_streams = SelectAll::new();
    }

    fn dispatch_packet_to_clients(&mut self, packet: &Packet) -> MonitorMode {
        if packet.get_source() == PacketSource::Client {
            return MonitorMode::Bypass;
        }

        let mut intercepted = false;
        let mut needs_cleanup = false;

        // 1. Scan interceptors first
        for active in &self.interceptors {
            if active.monitor_sender.is_closed() {
                needs_cleanup = true;
                continue;
            }
            if active.monitor.matches(packet) {
                match active.monitor_sender.try_send(packet.clone()) {
                    Ok(()) => {}
                    Err(mpsc::error::TrySendError::Full(_)) => {
                        log::warn!("Interceptor channel full; dropping packet");
                    }
                    Err(mpsc::error::TrySendError::Closed(_)) => {
                        needs_cleanup = true;
                    }
                }
                intercepted = true;
            }
        }

        // 2. Scan regular monitors (Stack monitor lives in stack_monitor field)
        for active in &self.monitors {
            if active.monitor_sender.is_closed() {
                needs_cleanup = true;
                continue;
            }

            if active.monitor.matches(packet) {
                match active.monitor_sender.try_send(packet.clone()) {
                    Ok(()) => {}
                    Err(mpsc::error::TrySendError::Full(_)) => {
                        log::warn!("Client monitor channel full; dropping packet");
                    }
                    Err(mpsc::error::TrySendError::Closed(_)) => {
                        needs_cleanup = true;
                    }
                }
            }
        }

        if needs_cleanup {
            self.interceptors.retain(|active| !active.monitor_sender.is_closed());
            self.monitors.retain(|active| !active.monitor_sender.is_closed());
        }

        if intercepted { MonitorMode::Intercept } else { MonitorMode::Monitor }
    }

    fn handle_send_packet_to_stack(&mut self, packet: Packet) -> bool {
        if self.hal_state == HalState::Shutdown {
            return false;
        }
        if packet.get_destination() != PacketDestination::Host {
            return false;
        }

        let Some(active) = &self.stack_monitor else {
            return false;
        };

        if active.monitor_sender.is_closed() {
            self.stack_monitor = None;
            return false;
        }

        if !active.monitor.matches(&packet) {
            return false;
        }

        match active.monitor_sender.try_send(packet) {
            Ok(()) => true,
            Err(mpsc::error::TrySendError::Full(_)) => {
                log::warn!("Stack monitor channel full; dropping packet");
                false
            }
            Err(mpsc::error::TrySendError::Closed(_)) => {
                self.stack_monitor = None;
                false
            }
        }
    }

    async fn on_packet_ready(&mut self, packet: Packet) {
        if self.hal_state == HalState::Shutdown {
            log::warn!("Router is not ready to receive packets in Shutdown state.");
            return;
        }
        packet.set_destination(PacketDestination::Host);

        let is_intercepted = self.dispatch_packet_to_clients(&packet) == MonitorMode::Intercept;

        if let Some(command_response_sender) = self.command_queue.handle_event(&packet) {
            let _ = command_response_sender.send(packet);
            if let Some(next_packet) = self.command_queue.take_next_pending_packet() {
                if let Some(router_task_sender) = self.weak_router_task_sender.upgrade() {
                    // We intentionally ignore the receiver to prevent self-deadlock in the
                    // actor's own event loop.
                    let (packet_dispatch_ack_sender, _) = oneshot::channel();
                    if let Err(err) = router_task_sender
                        .try_send(RouterTask::SendPacket(next_packet, packet_dispatch_ack_sender))
                    {
                        log::error!(
                            "Failed to dispatch next queued command packet to RouterActor: {:?}",
                            err
                        );
                    }
                }
            }
            return;
        }

        if !is_intercepted {
            // Deliver packet to stack monitor only if it was not intercepted by a client
            // nor already consumed by an active command response waiter in the queue.
            let _ = self.handle_send_packet_to_stack(packet);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chip::MockChipProvisioner;
    use crate::router::MonitorType;
    use crate::transport::MockTransportManager;
    use crate::transport::backend::MockTransportBackend;
    use std::sync::Mutex;
    use tokio::task;

    fn create_test_system() -> Arc<HalSystem> {
        Arc::new(HalSystem::new().expect("Failed to create HalSystem"))
    }

    async fn setup_router_with_mock_transport() -> (
        RouterHandle,
        RouterSystemHandle,
        mpsc::Sender<Result<Packet, TransportError>>,
        mpsc::Receiver<Packet>,
    ) {
        let (router, sys) = RouterActor::spawn(create_test_system());
        let (mock_transport_read_sender, mock_transport_read_receiver) =
            mpsc::channel::<Result<Packet, TransportError>>(128);
        let (mock_transport_write_sender, mock_transport_write_receiver) =
            mpsc::channel::<Packet>(128);

        let stream = tokio_stream::wrappers::ReceiverStream::new(mock_transport_read_receiver);
        let boxed_stream: BoxStream<'static, Result<Packet, TransportError>> = Box::pin(stream);
        let inbound_stream = Mutex::new(Some(boxed_stream));
        let mut mock_backend = MockTransportBackend::new();
        mock_backend.expect_transport_type().returning(|| TransportType::UartH4);
        mock_backend.expect_shutdown_hardware().returning(|| ());
        mock_backend.expect_notify_hal_state_change().returning(|_| ());
        mock_backend.expect_read().returning(move || {
            // TODO: b/544557777 - avoid using unwrap in tests.
            if let Some(stream) = inbound_stream.lock().unwrap().take() {
                stream
            } else {
                Box::pin(futures::stream::empty())
            }
        });
        mock_backend.expect_write().returning(move |packet| {
            let outbound_sender = mock_transport_write_sender.clone();
            Box::pin(async move {
                let _ = outbound_sender.send(packet).await;
                Ok(())
            })
        });
        let active_transport = ActiveTransport::new(create_test_system(), Arc::new(mock_backend));

        let mut mock_manager = MockTransportManager::new();
        mock_manager.expect_acquire_transport().returning(move |_| Ok(active_transport.clone()));
        mock_manager.expect_notify_hal_state_change().returning(|_| ());

        sys.set_transport_manager(Box::new(mock_manager)).await;

        (router, sys, mock_transport_read_sender, mock_transport_write_receiver)
    }

    async fn setup_test_router() -> (RouterHandle, RouterSystemHandle) {
        let (router, sys) = RouterActor::spawn(create_test_system());
        let mut mock_manager = MockTransportManager::new();
        mock_manager.expect_acquire_transport().returning(|_| {
            let mut mock_backend = MockTransportBackend::new();
            mock_backend.expect_transport_type().returning(|| TransportType::UartH4);
            mock_backend.expect_shutdown_hardware().returning(|| ());
            mock_backend.expect_notify_hal_state_change().returning(|_| ());
            mock_backend.expect_read().returning(|| Box::pin(futures::stream::empty()));
            mock_backend.expect_write().returning(|_| Box::pin(async { Ok(()) }));
            Ok(ActiveTransport::new(create_test_system(), Arc::new(mock_backend)))
        });
        mock_manager.expect_notify_hal_state_change().returning(|_| ());
        sys.set_transport_manager(Box::new(mock_manager)).await;
        (router, sys)
    }

    async fn transition_to_running(router: &RouterHandle, sys: &RouterSystemHandle) {
        let mut hal_state_receiver = router.subscribe_hal_state();
        sys.transition_state(HalState::Init).await;
        sys.transition_state(HalState::PreFirmwareDownload).await;
        sys.transition_state(HalState::FirmwareDownloading).await;
        sys.transition_state(HalState::FirmwareDownloadCompleted).await;
        sys.transition_state(HalState::FirmwareReady).await;
        sys.transition_state(HalState::BtChipReady).await;
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::Running).await;
    }

    #[tokio::test]
    async fn test_hal_state_machine_transitions() {
        let (router, sys) = RouterActor::spawn(create_test_system());
        let mut hal_state_receiver = router.subscribe_hal_state();
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        // Invalid transition directly from Shutdown to PreFirmwareDownload is ignored
        sys.transition_state(HalState::PreFirmwareDownload).await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        // Valid progression to Init
        sys.transition_state(HalState::Init).await;
        let _ = hal_state_receiver.changed().await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Init);

        // Invalid transition from Init directly to Running is rejected
        sys.transition_state(HalState::Running).await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Init);

        // Any state can transition to Shutdown at any time
        sys.transition_state(HalState::Shutdown).await;
        let _ = hal_state_receiver.changed().await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);
    }

    #[tokio::test]
    async fn test_router_monitor_registration_and_raii_cleanup() {
        let (router, sys) = RouterActor::spawn(create_test_system());

        let opcode = 0x0C03; // HciReset
        let monitor =
            HciMonitor::new_command_complete_event(opcode).with_mode(MonitorMode::Monitor);
        let monitor_receiver =
            router.register_monitor(monitor).await.expect("failed to register monitor");

        // Verify HalState tracking via watch receiver
        let mut hal_state_receiver = router.subscribe_hal_state();
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        transition_to_running(&router, &sys).await;
        let _ = hal_state_receiver.changed().await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Running);

        // Verify RAII self-cleaning: dropping receiver immediately closes the channel sender,
        // which causes dispatch_packet_to_clients to purge the monitor automatically.
        drop(monitor_receiver);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_stack_and_interceptor_dispatch() {
        let (router, sys, mock_transport_read_sender, _mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        // 1. Register a Stack monitor (`HciMonitor::new_stack_monitor()`)
        let mut stack_monitor_receiver = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");

        // 2. Register a regular client monitor (`MonitorMode::Monitor`)
        let mut client_monitor_receiver = router
            .register_monitor(HciMonitor::new_event(0x0E).with_mode(MonitorMode::Monitor))
            .await
            .expect("failed to register client monitor");

        // 3. Register an interceptor (`MonitorMode::Intercept`) for BQR events (0xFF sub-code 0x58)
        let mut intercept_monitor_receiver = router
            .register_monitor(HciMonitor::new_bqr_event().with_mode(MonitorMode::Intercept))
            .await
            .expect("failed to register interceptor");

        // 4. Send normal event (0x0E) through mock read sender
        // Expected: regular monitor gets it and stack gets it, interceptor does NOT get it.
        let event_packet =
            Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        event_packet.set_destination(PacketDestination::Host);
        mock_transport_read_sender.send(Ok(event_packet.clone())).await.unwrap();
        assert_eq!(client_monitor_receiver.recv().await.unwrap(), event_packet);
        assert_eq!(stack_monitor_receiver.recv().await.unwrap(), event_packet);
        assert!(intercept_monitor_receiver.try_recv().is_err());

        // 5. Send BQR packet through mock read sender
        // Expected: interceptor gets it, stack does NOT get it (`intercepted == true`).
        let bqr_packet = Packet::try_from(vec![0x04, 0xff, 0x04, 0x58, 0x05, 0x00, 0x01]).unwrap();
        bqr_packet.set_destination(PacketDestination::Host);
        mock_transport_read_sender.send(Ok(bqr_packet.clone())).await.unwrap();
        assert_eq!(intercept_monitor_receiver.recv().await.unwrap(), bqr_packet);
        assert!(stack_monitor_receiver.try_recv().is_err());
        assert!(client_monitor_receiver.try_recv().is_err());

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_send_packet_when_shutdown_returns_false() {
        let (router, sys) = RouterActor::spawn(create_test_system());
        let mut hal_state_receiver = router.subscribe_hal_state();
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        let packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        // Since router starts in HalState::Shutdown, send must return false immediately
        assert_eq!(router.send(packet.clone()).await, false);
        assert_eq!(router.send_command_no_ack(packet).await, false);

        // Transition to Running and verify via watch receiver
        transition_to_running(&router, &sys).await;
        let _ = hal_state_receiver.changed().await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Running);

        // Shutdown cleanly returns to Shutdown state
        sys.shutdown().await;
        let _ = hal_state_receiver.changed().await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);
    }

    #[tokio::test]
    async fn test_router_send_command_and_response_matching() {
        let (router, sys, mock_transport_read_sender, mut mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let mut stack_monitor_receiver = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");
        let mut client_monitor_receiver = router
            .register_monitor(HciMonitor::new_event(0x0E).with_mode(MonitorMode::Monitor))
            .await
            .expect("failed to register client monitor");

        // Send HciReset command (opcode 0x0C03) and await response
        let cmd_reset = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        let command_response_receiver =
            router.send_command(cmd_reset.clone()).await.expect("failed to send command");

        // Verify transport received the command from host
        let sent_packet =
            mock_transport_write_receiver.recv().await.expect("transport should receive cmd_reset");
        assert_eq!(sent_packet.get_hci_command_opcode(), Some(0x0C03));

        // Simulate controller responding with CommandComplete (0x0E) for opcode 0x0C03
        let evt_reset = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        mock_transport_read_sender
            .send(Ok(evt_reset.clone()))
            .await
            .expect("mock read sender failed");

        // 1. Verify oneshot receiver resolves with the exact complete event
        let response =
            command_response_receiver.await.expect("send_command oneshot should resolve");
        assert_eq!(response, evt_reset);

        // 2. Verify regular client monitor receives the event, but stack monitor ignores it
        // because cmd_queue consumes the response before stack dispatch.
        assert_eq!(client_monitor_receiver.recv().await.unwrap(), evt_reset);
        assert!(stack_monitor_receiver.try_recv().is_err());

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_send_command_no_ack_and_client_bypass() {
        let (router, sys, _mock_transport_read_sender, mut mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let mut client_monitor_receiver = router
            .register_monitor(HciMonitor::new_command(0x0C03).with_mode(MonitorMode::Monitor))
            .await
            .expect("failed to register client monitor");

        // 1. Stack command via send_command_no_ack triggers observational monitors
        let cmd_reset = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        assert_eq!(router.send_command_no_ack(cmd_reset.clone()).await, true);
        assert!(mock_transport_write_receiver.recv().await.is_some());
        assert!(client_monitor_receiver.recv().await.is_some());

        // 2. Client-sourced command bypasses all client monitors (`MonitorMode::Bypass`)
        let client_cmd = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        client_cmd.set_source(PacketSource::Client);
        assert_eq!(router.send(client_cmd).await, true);
        assert!(mock_transport_write_receiver.recv().await.is_some());
        assert!(client_monitor_receiver.try_recv().is_err()); // Client packets bypass monitors!

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_dispatch_to_clients_intercept_vs_stack() {
        let (router, sys, mock_transport_read_sender, _mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let mut stack_monitor_receiver = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");
        let mut client_monitor_receiver = router
            .register_monitor(HciMonitor::new_event(0x0E).with_mode(MonitorMode::Monitor))
            .await
            .expect("failed to register client monitor");
        let mut intercept_monitor_receiver = router
            .register_monitor(HciMonitor::new_bqr_event().with_mode(MonitorMode::Intercept))
            .await
            .expect("failed to register interceptor");

        // 1. Send normal event (0x0E) - neither intercepted nor cmd_response
        // Expected: regular monitor receives it, and stack receives it. Interceptor does not.
        let evt_reset = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        mock_transport_read_sender.send(Ok(evt_reset.clone())).await.unwrap();
        assert_eq!(client_monitor_receiver.recv().await.unwrap(), evt_reset);
        assert_eq!(stack_monitor_receiver.recv().await.unwrap(), evt_reset);
        assert!(intercept_monitor_receiver.try_recv().is_err());

        // 2. Send BQR event (0xFF subcode 0x58) - intercepted by intercept_monitor_receiver
        // Expected: interceptor receives it, STACK IS SKIPPED (`intercepted == true`)!
        let bqr_packet = Packet::try_from(vec![0x04, 0xff, 0x04, 0x58, 0x05, 0x00, 0x01]).unwrap();
        mock_transport_read_sender.send(Ok(bqr_packet.clone())).await.unwrap();
        assert_eq!(intercept_monitor_receiver.recv().await.unwrap(), bqr_packet);
        assert!(stack_monitor_receiver.try_recv().is_err());

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_replace_hci_packet_by_client() {
        let (router, sys, mock_transport_read_sender, _mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let mut stack_monitor_receiver = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");
        let mut intercept_monitor_receiver = router
            .register_monitor(HciMonitor::new_event(0xFF).with_mode(MonitorMode::Intercept))
            .await
            .expect("failed to register interceptor");

        // Controller sends Event A (0xFF vendor event before intercept)
        let event_a = Packet::try_from(vec![0x04, 0xff, 0x02, 0x01, 0x02]).unwrap();
        mock_transport_read_sender.send(Ok(event_a.clone())).await.unwrap();

        // Interceptor intercepts Event A, replacing it with Event B sent via `send` or simulated injection
        let intercepted =
            intercept_monitor_receiver.recv().await.expect("interceptor receives event_a");
        assert_eq!(intercepted, event_a);
        assert!(stack_monitor_receiver.try_recv().is_err()); // Stack did not receive event_a!

        // Now client/interceptor injects replacement Event B (or modified data) for the stack
        let event_b = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        mock_transport_read_sender.send(Ok(event_b.clone())).await.unwrap();
        assert_eq!(
            stack_monitor_receiver.recv().await.expect("stack receives replacement event_b"),
            event_b
        );

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_initialize_triggers_provisioning() {
        let (router, sys) = setup_test_router().await;
        let mut hal_state_receiver = router.subscribe_hal_state();
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        assert_eq!(sys.initialize().await, true);

        // Await background firmware download progression to Running (via BtChipReady)
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::Running).await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Running);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_set_chip_provisioner_and_initialize() {
        let (router, sys) = setup_test_router().await;
        let mut hal_state_receiver = router.subscribe_hal_state();
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        // Explicitly set a chip provisioner factory before initiating setup
        let factory: ChipProvisionerFactory = Arc::new(|| Arc::new(DefaultChipProvisioner::new()));
        sys.set_chip_provisioner(factory.clone()).await;
        // Setting a second time is ignored because it can only be set once
        sys.set_chip_provisioner(factory.clone()).await;

        assert_eq!(sys.initialize().await, true);
        // Setting after initialization is ignored because router is active and factory is set
        sys.set_chip_provisioner(factory).await;

        // Await background firmware download progression to Running (via BtChipReady)
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::Running).await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Running);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_initialize_state_guards() {
        let (router, sys) = setup_test_router().await;
        let mut hal_state_receiver = router.subscribe_hal_state();
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        // 1. Initializing from Shutdown starts background provisioning and succeeds
        assert_eq!(sys.initialize().await, true);
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::Running).await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Running);

        // 2. Initializing when already in Running returns false
        assert_eq!(sys.initialize().await, false);

        // 3. Transition to Closing; initializing while in Closing returns false
        sys.transition_state(HalState::Closing).await;
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::Closing).await;
        assert_eq!(sys.initialize().await, false);

        // 4. Transition to BtChipReady (Accelerated BT ON / fallback), initializing returns true
        sys.transition_state(HalState::BtChipReady).await;
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::BtChipReady).await;
        assert_eq!(sys.initialize().await, true);

        // 5. Jump back to Init (simulating in-progress initialization), initializing returns true
        sys.transition_state(HalState::Shutdown).await;
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::Shutdown).await;
        sys.transition_state(HalState::Init).await;
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::Init).await;
        assert_eq!(sys.initialize().await, true);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_double_shutdown() {
        let (_router, sys) = RouterActor::spawn(create_test_system());
        sys.shutdown().await;
        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_ignores_inbound_packets_in_shutdown() {
        let (router, sys, mock_transport_read_sender, _mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        let mut stack_monitor_receiver = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register monitor");

        // Inject inbound packet from controller while router is still in HalState::Shutdown
        let test_packet = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        mock_transport_read_sender.send(Ok(test_packet.clone())).await.unwrap();

        // Synchronize with actor event loop by executing a state transition ack
        sys.transition_state(HalState::Shutdown).await;

        // Verify monitor did NOT receive the packet because HAL state was Shutdown
        assert!(stack_monitor_receiver.try_recv().is_err());

        // Now transition router to Running and verify inbound packet processing works normally
        transition_to_running(&router, &sys).await;
        mock_transport_read_sender.send(Ok(test_packet.clone())).await.unwrap();
        assert_eq!(
            stack_monitor_receiver.recv().await.expect("monitor receives packet when Running"),
            test_packet
        );

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_close_from_running_transitions_through_closing_to_shutdown() {
        let (router, sys) = setup_test_router().await;
        let mut hal_state_receiver = router.subscribe_hal_state();
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        assert_eq!(sys.initialize().await, true);
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::Running).await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Running);

        // Closing when Running transitions through Closing before terminating in Shutdown
        sys.close().await;
        let _ = hal_state_receiver.wait_for(|&s| s == HalState::Shutdown).await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);
    }

    #[tokio::test]
    async fn test_router_close_when_shutdown_does_nothing() {
        let (router, sys) = setup_test_router().await;
        let hal_state_receiver = router.subscribe_hal_state();
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        sys.close().await;
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);
    }

    #[tokio::test]
    async fn test_dynamic_transport_acquisition_and_caching() {
        let (router, sys) = RouterActor::spawn(create_test_system());
        let (mock_transport_read_sender, mock_transport_read_receiver) =
            mpsc::channel::<Result<Packet, TransportError>>(128);
        let (mock_transport_write_sender, mut mock_transport_write_receiver) =
            mpsc::channel::<Packet>(128);

        let stream = tokio_stream::wrappers::ReceiverStream::new(mock_transport_read_receiver);
        let boxed_stream: BoxStream<'static, Result<Packet, TransportError>> = Box::pin(stream);
        let inbound_stream = Mutex::new(Some(boxed_stream));
        let mut mock_uarth4 = MockTransportBackend::new();
        mock_uarth4.expect_transport_type().returning(|| TransportType::UartH4);
        mock_uarth4.expect_shutdown_hardware().returning(|| ());
        mock_uarth4.expect_notify_hal_state_change().returning(|_| ());
        mock_uarth4.expect_read().returning(move || {
            if let Some(stream) = inbound_stream.lock().unwrap().take() {
                stream
            } else {
                Box::pin(futures::stream::empty())
            }
        });
        mock_uarth4.expect_write().returning(move |packet| {
            let outbound_sender = mock_transport_write_sender.clone();
            Box::pin(async move {
                let _ = outbound_sender.send(packet).await;
                Ok(())
            })
        });
        let active_uarth4 = ActiveTransport::new(create_test_system(), Arc::new(mock_uarth4));

        let mut mock_manager = MockTransportManager::new();
        mock_manager
            .expect_acquire_transport()
            .with(mockall::predicate::eq(TransportType::Default))
            .returning(|_| {
                let mut default_backend = MockTransportBackend::new();
                default_backend.expect_transport_type().returning(|| TransportType::Default);
                default_backend.expect_shutdown_hardware().returning(|| ());
                default_backend.expect_notify_hal_state_change().returning(|_| ());
                default_backend.expect_read().returning(|| Box::pin(futures::stream::empty()));
                default_backend.expect_write().returning(|_| Box::pin(async { Ok(()) }));
                Ok(ActiveTransport::new(create_test_system(), Arc::new(default_backend)))
            });

        // UartH4 should be acquired EXACTLY ONCE even when sending multiple UartH4 packets
        mock_manager
            .expect_acquire_transport()
            .with(mockall::predicate::eq(TransportType::UartH4))
            .times(1)
            .returning(move |_| Ok(active_uarth4.clone()));
        mock_manager.expect_notify_hal_state_change().returning(|_| ());

        sys.set_transport_manager(Box::new(mock_manager)).await;
        transition_to_running(&router, &sys).await;

        let mut client_monitor_receiver = router
            .register_monitor(HciMonitor::new_command(0x0C03).with_mode(MonitorMode::Monitor))
            .await
            .expect("failed to register client monitor");

        // 1. Send first packet targeting UartH4 -> invokes acquire_transport and caches in map
        let packet_1 = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x01]).unwrap();
        packet_1.set_transport(TransportType::UartH4);
        assert_eq!(router.send(packet_1.clone()).await, true);
        assert_eq!(mock_transport_write_receiver.recv().await.unwrap(), packet_1);
        assert_eq!(client_monitor_receiver.recv().await.unwrap(), packet_1);

        // 2. Send second packet targeting UartH4 -> reuses cached transport from map
        let packet_2 = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x02]).unwrap();
        packet_2.set_transport(TransportType::UartH4);
        assert_eq!(router.send(packet_2.clone()).await, true);
        assert_eq!(mock_transport_write_receiver.recv().await.unwrap(), packet_2);
        assert_eq!(client_monitor_receiver.recv().await.unwrap(), packet_2);

        // 3. Verify inbound packets on the acquired UartH4 read stream are cleanly received
        let mut event_monitor_receiver = router
            .register_monitor(HciMonitor::new_event(0x0E).with_mode(MonitorMode::Monitor))
            .await
            .expect("failed to register event monitor");
        let event_packet =
            Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        mock_transport_read_sender.send(Ok(event_packet.clone())).await.unwrap();
        assert_eq!(event_monitor_receiver.recv().await.unwrap(), event_packet);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_acquire_transport_failure() {
        let (router, sys) = RouterActor::spawn(create_test_system());
        let mut mock_manager = MockTransportManager::new();

        // Default transport succeeds on initialization
        mock_manager
            .expect_acquire_transport()
            .with(mockall::predicate::eq(TransportType::Default))
            .returning(|_| {
                let mut default_backend = MockTransportBackend::new();
                default_backend.expect_transport_type().returning(|| TransportType::Default);
                default_backend.expect_shutdown_hardware().returning(|| ());
                default_backend.expect_notify_hal_state_change().returning(|_| ());
                default_backend.expect_read().returning(|| Box::pin(futures::stream::empty()));
                default_backend.expect_write().returning(|_| Box::pin(async { Ok(()) }));
                Ok(ActiveTransport::new(create_test_system(), Arc::new(default_backend)))
            });

        // UartH4 fails to acquire (simulating hardware acquisition failure)
        mock_manager
            .expect_acquire_transport()
            .with(mockall::predicate::eq(TransportType::UartH4))
            .returning(|_| Err(TransportError::HardwareError("Simulated hardware error".into())));

        mock_manager.expect_notify_hal_state_change().returning(|_| ());

        sys.set_transport_manager(Box::new(mock_manager)).await;
        transition_to_running(&router, &sys).await;

        // Attempt to send packet targeting UartH4 -> acquire_transport fails, send returns false
        let packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        packet.set_transport(TransportType::UartH4);
        assert_eq!(router.send(packet.clone()).await, false);
        assert_eq!(router.send_command_no_ack(packet).await, false);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_initialize_fails_when_default_transport_acquisition_fails() {
        let (router, sys) = RouterActor::spawn(create_test_system());
        let mut mock_manager = MockTransportManager::new();

        // Default transport acquisition fails immediately
        mock_manager
            .expect_acquire_transport()
            .with(mockall::predicate::eq(TransportType::Default))
            .returning(|_| Err(TransportError::HardwareError("Default transport failure".into())));

        sys.set_transport_manager(Box::new(mock_manager)).await;
        assert_eq!(sys.initialize().await, false);
        assert_eq!(*router.subscribe_hal_state().borrow(), HalState::Shutdown);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_stack_client_inbound_and_send_packet_to_stack_edge_cases() {
        let (router, sys, mock_transport_read_sender, _mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;

        // 0. Before running / when shut down, send_packet_to_stack returns false
        let event_packet =
            Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        event_packet.set_destination(PacketDestination::Host);
        assert_eq!(router.send_packet_to_stack(event_packet.clone()).await, false);

        transition_to_running(&router, &sys).await;

        // 1. Without stack monitor registered, send_packet_to_stack returns false
        assert_eq!(router.send_packet_to_stack(event_packet.clone()).await, false);

        let mut stack_monitor_receiver = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");

        // 2. Direct invocation of send_packet_to_stack with valid Host destination succeeds
        assert_eq!(router.send_packet_to_stack(event_packet.clone()).await, true);
        assert_eq!(stack_monitor_receiver.recv().await.unwrap(), event_packet);

        // 3. send_packet_to_stack with destination Controller fails and is ignored by stack
        let command_packet = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        command_packet.set_destination(PacketDestination::Controller);
        assert_eq!(router.send_packet_to_stack(command_packet.clone()).await, false);
        assert!(stack_monitor_receiver.try_recv().is_err());

        // 4. Inbound packet from mock transport directly delivered to stack monitor
        mock_transport_read_sender.send(Ok(event_packet.clone())).await.unwrap();
        assert_eq!(stack_monitor_receiver.recv().await.unwrap(), event_packet);

        // 5. Intercepted inbound packet is NOT delivered to stack monitor
        let mut interceptor_receiver = router
            .register_monitor(HciMonitor::new_event(0x0E).with_mode(MonitorMode::Intercept))
            .await
            .expect("failed to register interceptor");
        mock_transport_read_sender.send(Ok(event_packet.clone())).await.unwrap();
        assert_eq!(interceptor_receiver.recv().await.unwrap(), event_packet);
        task::yield_now().await;
        assert!(stack_monitor_receiver.try_recv().is_err());

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_stack_client_ignores_command_complete_handled_by_cmd_queue() {
        let (router, sys, mock_transport_read_sender, mut mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let mut stack_monitor_receiver = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");

        // Transmit command opcode 0x0C03 via send_command (which queues callback in cmd_queue)
        let command = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        let command_response_receiver =
            router.send_command(command.clone()).await.expect("failed to send command");
        assert_eq!(mock_transport_write_receiver.recv().await.unwrap(), command);

        // Inject CommandComplete event from mock transport matching opcode 0x0C03
        let response = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        response.set_destination(PacketDestination::Host);
        mock_transport_read_sender.send(Ok(response.clone())).await.unwrap();

        // cmd_queue handles the response and resolves the caller's oneshot receiver
        assert_eq!(command_response_receiver.await.unwrap(), response);

        // Verify Stack monitor did NOT receive the command complete since cmd_queue handled it
        task::yield_now().await;
        assert!(stack_monitor_receiver.try_recv().is_err());

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_client_monitors_receive_command_complete_handled_by_cmd_queue() {
        let (router, sys, mock_transport_read_sender, mut mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        // 1. Register a regular observational client monitor for Event 0x0E (CommandComplete)
        let mut client_monitor = router
            .register_monitor(HciMonitor::new_event(0x0E))
            .await
            .expect("failed to register client monitor");

        // 2. Register a stack monitor
        let mut stack_monitor = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");

        // 3. Transmit command opcode 0x0C03 via send_command
        let command = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        let command_response_receiver =
            router.send_command(command.clone()).await.expect("failed to send command");
        assert_eq!(mock_transport_write_receiver.recv().await.unwrap(), command);

        // 4. Inject CommandComplete event matching opcode 0x0C03
        let response = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        mock_transport_read_sender.send(Ok(response.clone())).await.unwrap();
        let expected_response = response.clone();
        expected_response.set_destination(PacketDestination::Host);

        // 5. Assert cmd_queue resolved the oneshot receiver
        assert_eq!(command_response_receiver.await.unwrap(), expected_response);

        // 6. Assert regular client monitor DID receive the event!
        assert_eq!(client_monitor.recv().await.unwrap(), expected_response);

        // 7. Assert stack monitor did NOT receive the event since cmd_queue consumed it!
        // TODO: b/544604792 - Improve import coding style.
        tokio::task::yield_now().await;
        assert!(stack_monitor.try_recv().is_err());

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_send_and_receive_acl_sco_iso_data_callbacks() {
        let (router, sys, mock_transport_read_sender, mut mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let mut stack_monitor = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");

        // 1. Send outbound ACL packet (0x02) from Stack to Controller
        let acl_out = Packet::try_from(vec![0x02, 0x01, 0x00, 0x01, 0xAA]).unwrap();
        assert_eq!(router.send(acl_out.clone()).await, true);
        assert_eq!(mock_transport_write_receiver.recv().await.unwrap(), acl_out);

        // 2. Receive inbound ACL packet (0x02) from Controller to Host
        let acl_in = Packet::try_from(vec![0x02, 0x02, 0x00, 0x01, 0xBB]).unwrap();
        mock_transport_read_sender.send(Ok(acl_in.clone())).await.unwrap();
        let expected_acl_in = acl_in.clone();
        expected_acl_in.set_destination(PacketDestination::Host);
        assert_eq!(stack_monitor.recv().await.unwrap(), expected_acl_in);

        // 3. Receive inbound SCO packet (0x03) from Controller to Host
        let sco_in = Packet::try_from(vec![0x03, 0x01, 0x00, 0x01, 0xCC]).unwrap();
        mock_transport_read_sender.send(Ok(sco_in.clone())).await.unwrap();
        let expected_sco_in = sco_in.clone();
        expected_sco_in.set_destination(PacketDestination::Host);
        assert_eq!(stack_monitor.recv().await.unwrap(), expected_sco_in);

        // 4. Receive inbound ISO packet (0x05) from Controller to Host
        let iso_in = Packet::try_from(vec![0x05, 0x01, 0x00, 0x01, 0x00, 0xDD]).unwrap();
        mock_transport_read_sender.send(Ok(iso_in.clone())).await.unwrap();
        let expected_iso_in = iso_in.clone();
        expected_iso_in.set_destination(PacketDestination::Host);
        assert_eq!(stack_monitor.recv().await.unwrap(), expected_iso_in);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_intercept_thread_data() {
        let (router, sys, mock_transport_read_sender, _mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let mut stack_monitor = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");

        let mut interceptor = router
            .register_monitor(
                HciMonitor::new(MonitorType::Thread, 0x0102, PacketDestination::Host)
                    .with_mode(MonitorMode::Intercept),
            )
            .await
            .expect("failed to register thread interceptor");

        let thread_packet = Packet::try_from(vec![0x70, 0x02, 0x01, 0x04, 0x00]).unwrap();
        mock_transport_read_sender.send(Ok(thread_packet.clone())).await.unwrap();
        let expected = thread_packet.clone();
        expected.set_destination(PacketDestination::Host);

        assert_eq!(interceptor.recv().await.unwrap(), expected);
        assert!(stack_monitor.try_recv().is_err());

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_complex_intercept_scenario_a() {
        // [Stack] ===(Command A)==> [HAL] ===(Command B)==> [Controller]
        // [Stack] <==( Event A )==  [HAL] <==( Event B )===
        let (router, sys, mock_transport_read_sender, mut mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let mut stack_receiver = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");

        let command_a = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        let command_b = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x01, 0x00]).unwrap();
        command_b.set_source(PacketSource::Client);

        let event_a = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        let event_b =
            Packet::try_from(vec![0x04, 0x0e, 0x05, 0x01, 0x03, 0x0c, 0x01, 0x00]).unwrap();

        let mut interceptor = router
            .register_monitor(HciMonitor::new_command(0x0C03).with_mode(MonitorMode::Intercept))
            .await
            .expect("failed to register interceptor");

        // 1. Stack sends Command A -> Intercepted, NOT written to transport
        assert_eq!(router.send(command_a).await, true);
        assert_eq!(interceptor.recv().await.unwrap().get_hci_command_opcode(), Some(0x0C03));

        // 2. Interceptor transmits Command B -> Bypasses monitors, written to transport
        let cmd_b_response_receiver =
            router.send_command(command_b.clone()).await.expect("failed to send command B");
        assert_eq!(mock_transport_write_receiver.recv().await.unwrap(), command_b);

        // 3. Controller sends Event B -> Router delivers to Command B's response receiver
        mock_transport_read_sender.send(Ok(event_b.clone())).await.unwrap();
        assert_eq!(cmd_b_response_receiver.await.unwrap(), event_b);

        // 4. Interceptor synthesizes Event A and delivers directly to Stack
        let event_a_host = event_a.clone();
        event_a_host.set_destination(PacketDestination::Host);
        assert_eq!(router.send_packet_to_stack(event_a_host.clone()).await, true);
        assert_eq!(stack_receiver.recv().await.unwrap(), event_a_host);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_complex_intercept_scenario_b() {
        // [Stack] ===(Command A)==> [HAL]
        // [Stack] <==( Event A )======|
        //                              ===(Command B)==> [Controller]
        //                             [HAL] <==( Event B )===
        let (router, sys, mock_transport_read_sender, mut mock_transport_write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let mut stack_receiver = router
            .register_monitor(HciMonitor::new_stack_monitor())
            .await
            .expect("failed to register stack monitor");

        let command_a = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        let command_b = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x01, 0x00]).unwrap();
        command_b.set_source(PacketSource::Client);

        let event_a = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        event_a.set_destination(PacketDestination::Host);
        let event_b =
            Packet::try_from(vec![0x04, 0x0e, 0x05, 0x01, 0x03, 0x0c, 0x01, 0x00]).unwrap();

        let mut interceptor = router
            .register_monitor(HciMonitor::new_command(0x0C03).with_mode(MonitorMode::Intercept))
            .await
            .expect("failed to register interceptor");

        // 1. Stack sends Command A -> Intercepting client receives it
        assert_eq!(router.send(command_a).await, true);
        assert!(interceptor.recv().await.is_some());

        // 2. Interceptor immediately sends synthesized Event A back to Stack
        assert_eq!(router.send_packet_to_stack(event_a.clone()).await, true);
        assert_eq!(stack_receiver.recv().await.unwrap(), event_a);

        // 3. Intercepting client transmits Command B to Controller
        let cmd_b_response_receiver =
            router.send_command(command_b.clone()).await.expect("failed to send command B");
        assert_eq!(mock_transport_write_receiver.recv().await.unwrap(), command_b);

        // 4. Controller responds with Event B -> resolved via cmd_queue
        mock_transport_read_sender.send(Ok(event_b.clone())).await.unwrap();
        assert_eq!(cmd_b_response_receiver.await.unwrap(), event_b);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_ignore_state_update_after_shutdown_no_crash() {
        let (router, sys) = RouterActor::spawn(create_test_system());
        sys.shutdown().await;
        assert_eq!(router.get_hal_state(), HalState::Shutdown);

        sys.transition_state(HalState::FirmwareDownloading).await;
        sys.transition_state(HalState::FirmwareDownloadCompleted).await;
        sys.transition_state(HalState::FirmwareReady).await;

        tokio::task::yield_now().await;
        assert_eq!(router.get_hal_state(), HalState::Shutdown);
    }

    #[tokio::test]
    async fn test_router_send_command_twice_without_event() {
        let (router, sys, _read_sender, mut write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let cmd_reset = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        let cmd_set_le = Packet::try_from(vec![0x01, 0x6d, 0x0c, 0x02, 0x01, 0x00]).unwrap();

        // 1. Send first command -> immediately sent to transport
        let _res1_receiver =
            router.send_command(cmd_reset.clone()).await.expect("failed to send first command");
        assert_eq!(write_receiver.recv().await.unwrap(), cmd_reset);

        // 2. Send second command while first is pending without event
        let _res2_receiver =
            router.send_command(cmd_set_le.clone()).await.expect("failed to queue second command");

        // 3. Second command should be queued and NOT sent to transport
        tokio::task::yield_now().await;
        assert!(write_receiver.try_recv().is_err());

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_send_command_twice_with_event() {
        let (router, sys, read_sender, mut write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let cmd_reset = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        let evt_reset = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        let cmd_set_le = Packet::try_from(vec![0x01, 0x6d, 0x0c, 0x02, 0x01, 0x00]).unwrap();
        let evt_set_le = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x6d, 0x0c, 0x00]).unwrap();

        // 1. Send first command and receive event before sending second command
        let res1_receiver = router.send_command(cmd_reset.clone()).await.expect("failed command 1");
        assert_eq!(write_receiver.recv().await.unwrap(), cmd_reset);

        read_sender.send(Ok(evt_reset.clone())).await.unwrap();
        let expected_evt_reset = evt_reset.clone();
        expected_evt_reset.set_destination(PacketDestination::Host);
        assert_eq!(res1_receiver.await.unwrap(), expected_evt_reset);

        // 2. Queue now empty; send second command -> sent to transport immediately
        let res2_receiver =
            router.send_command(cmd_set_le.clone()).await.expect("failed command 2");
        assert_eq!(write_receiver.recv().await.unwrap(), cmd_set_le);

        read_sender.send(Ok(evt_set_le.clone())).await.unwrap();
        let expected_evt_set_le = evt_set_le.clone();
        expected_evt_set_le.set_destination(PacketDestination::Host);
        assert_eq!(res2_receiver.await.unwrap(), expected_evt_set_le);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_send_command_twice_with_late_event() {
        let (router, sys, read_sender, mut write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let cmd_reset = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        let evt_reset = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        let cmd_set_le = Packet::try_from(vec![0x01, 0x6d, 0x0c, 0x02, 0x01, 0x00]).unwrap();
        let evt_set_le = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x6d, 0x0c, 0x00]).unwrap();

        // 1. Send first command
        let res1_receiver = router.send_command(cmd_reset.clone()).await.expect("failed command 1");
        assert_eq!(write_receiver.recv().await.unwrap(), cmd_reset);

        // 2. Send second command before Event 1 arrives -> queued, not written
        let res2_receiver =
            router.send_command(cmd_set_le.clone()).await.expect("failed command 2");
        tokio::task::yield_now().await;
        assert!(write_receiver.try_recv().is_err());

        // 3. Late Event 1 arrives -> resolves command 1 & triggers dispatch of command 2
        read_sender.send(Ok(evt_reset.clone())).await.unwrap();
        let expected_evt_reset = evt_reset.clone();
        expected_evt_reset.set_destination(PacketDestination::Host);
        assert_eq!(res1_receiver.await.unwrap(), expected_evt_reset);

        // 4. Second command should now be popped and sent to transport!
        assert_eq!(write_receiver.recv().await.unwrap(), cmd_set_le);

        // 5. Event 2 arrives -> resolves second command
        read_sender.send(Ok(evt_set_le.clone())).await.unwrap();
        let expected_evt_set_le = evt_set_le.clone();
        expected_evt_set_le.set_destination(PacketDestination::Host);
        assert_eq!(res2_receiver.await.unwrap(), expected_evt_set_le);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_send_command_pipelined_three_commands() {
        let (router, sys, read_sender, mut write_receiver) =
            setup_router_with_mock_transport().await;
        transition_to_running(&router, &sys).await;

        let cmd_a = Packet::try_from(vec![0x01, 0x03, 0x0c, 0x00]).unwrap();
        let evt_a = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00]).unwrap();
        let cmd_b = Packet::try_from(vec![0x01, 0x6d, 0x0c, 0x02, 0x01, 0x00]).unwrap();
        let evt_b = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x6d, 0x0c, 0x00]).unwrap();
        let cmd_c = Packet::try_from(vec![0x01, 0x01, 0x04, 0x00]).unwrap();
        let evt_c = Packet::try_from(vec![0x04, 0x0e, 0x04, 0x01, 0x01, 0x04, 0x00]).unwrap();

        // 1. Send all 3 commands in rapid succession before any response arrives
        let res_a = router.send_command(cmd_a.clone()).await.expect("failed A");
        let res_b = router.send_command(cmd_b.clone()).await.expect("failed B");
        let res_c = router.send_command(cmd_c.clone()).await.expect("failed C");

        // Command A immediately sent to hardware transport; B and C queued
        assert_eq!(write_receiver.recv().await.unwrap(), cmd_a);
        tokio::task::yield_now().await;
        assert!(write_receiver.try_recv().is_err());

        // 2. Event A arrives -> resolves A, triggers SendPacket for B without stalling behind C
        read_sender.send(Ok(evt_a.clone())).await.unwrap();
        let expected_evt_a = evt_a.clone();
        expected_evt_a.set_destination(PacketDestination::Host);
        assert_eq!(res_a.await.unwrap(), expected_evt_a);
        assert_eq!(write_receiver.recv().await.unwrap(), cmd_b);

        // 3. Event B arrives -> resolves B, triggers SendPacket for C
        read_sender.send(Ok(evt_b.clone())).await.unwrap();
        let expected_evt_b = evt_b.clone();
        expected_evt_b.set_destination(PacketDestination::Host);
        assert_eq!(res_b.await.unwrap(), expected_evt_b);
        assert_eq!(write_receiver.recv().await.unwrap(), cmd_c);

        // 4. Event C arrives -> resolves C
        read_sender.send(Ok(evt_c.clone())).await.unwrap();
        let expected_evt_c = evt_c.clone();
        expected_evt_c.set_destination(PacketDestination::Host);
        assert_eq!(res_c.await.unwrap(), expected_evt_c);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_initialize_staged_provisioning_and_state_progression() {
        let (router, sys) = setup_test_router().await;
        let hal_state_receiver = router.subscribe_hal_state();
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);

        let mut mock_prov = MockChipProvisioner::new();
        let init_state_receiver = hal_state_receiver.clone();
        mock_prov.expect_initialize().times(1).returning(move |_, _| {
            assert_eq!(*init_state_receiver.borrow(), HalState::Init);
        });

        let pre_download_state_receiver = hal_state_receiver.clone();
        mock_prov.expect_pre_firmware_download().times(1).returning(move || {
            assert_eq!(*pre_download_state_receiver.borrow(), HalState::PreFirmwareDownload);
            Box::pin(async { true })
        });

        let downloading_state_receiver = hal_state_receiver.clone();
        mock_prov.expect_firmware_downloading().times(1).returning(move || {
            assert_eq!(*downloading_state_receiver.borrow(), HalState::FirmwareDownloading);
            Box::pin(async { true })
        });

        let download_completed_state_receiver = hal_state_receiver.clone();
        mock_prov.expect_firmware_download_completed().times(1).returning(move || {
            assert_eq!(
                *download_completed_state_receiver.borrow(),
                HalState::FirmwareDownloadCompleted
            );
            Box::pin(async { true })
        });

        let firmware_ready_state_receiver = hal_state_receiver.clone();
        mock_prov.expect_firmware_ready().times(1).returning(move || {
            assert_eq!(*firmware_ready_state_receiver.borrow(), HalState::FirmwareReady);
            Box::pin(async { true })
        });

        let bt_chip_ready_state_receiver = hal_state_receiver.clone();
        mock_prov.expect_bt_chip_ready().times(1).returning(move || {
            let state = *bt_chip_ready_state_receiver.borrow();
            assert!(state == HalState::BtChipReady || state == HalState::Running);
            Box::pin(async { true })
        });
        mock_prov.expect_stop().returning(|| ());

        let mock_prov_holder = Arc::new(Mutex::new(Some(mock_prov)));
        let factory: ChipProvisionerFactory = Arc::new(move || {
            let prov = mock_prov_holder.lock().unwrap().take().expect("factory called twice");
            Arc::new(prov)
        });
        sys.set_chip_provisioner(factory).await;

        // Verify that initialize resolves with true after all stages finish sequentially
        assert_eq!(sys.initialize().await, true);
        let mut final_running_state_receiver = hal_state_receiver.clone();
        let _ = final_running_state_receiver.wait_for(|&s| s == HalState::Running).await;
        assert_eq!(*final_running_state_receiver.borrow(), HalState::Running);

        sys.shutdown().await;
    }

    #[tokio::test]
    async fn test_router_firmware_download_failure_transitions_to_shutdown() {
        let (router, sys) = setup_test_router().await;
        let mut hal_state_receiver = router.subscribe_hal_state();

        let mut mock_prov = MockChipProvisioner::new();
        mock_prov.expect_initialize().times(1).returning(|_, _| ());
        mock_prov.expect_pre_firmware_download().times(1).returning(|| Box::pin(async { false }));
        mock_prov.expect_stop().returning(|| ());
        let mock_prov_holder = Arc::new(Mutex::new(Some(mock_prov)));
        sys.set_chip_provisioner(Arc::new(move || {
            let p = mock_prov_holder.lock().unwrap().take().unwrap();
            Arc::new(p) as Arc<dyn ChipProvisioner>
        }))
        .await;

        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);
        let init_res = sys.initialize().await;
        assert_eq!(init_res, false);

        while *hal_state_receiver.borrow() != HalState::Shutdown {
            hal_state_receiver.changed().await.unwrap();
        }
        assert_eq!(*hal_state_receiver.borrow(), HalState::Shutdown);
        sys.shutdown().await;
    }
}
