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

//! RouterActor asynchronous event loop, self-cleaning monitor registry, and state broadcasting.

use crate::chip::{ChipProvisioner, ChipProvisionerFactory, DefaultChipProvisioner};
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
    pub(crate) fn spawn() -> (RouterHandle, RouterSystemHandle) {
        let (task_sender, task_receiver) = mpsc::channel(DEFAULT_CHANNEL_CAPACITY);
        let (sys_sender, sys_receiver) = mpsc::channel(DEFAULT_CHANNEL_CAPACITY);
        let (hal_state_sender, hal_state_receiver) = watch::channel(HalState::Shutdown);
        let sys_handle = RouterSystemHandle::new(sys_sender.clone());
        let handle = RouterHandle::new(task_sender.clone(), hal_state_receiver);

        let mut actor = Self {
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
        packet.set_direction(PacketDestination::Controller);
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
        packet.set_direction(PacketDestination::Controller);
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
        packet.set_direction(PacketDestination::Controller);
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
            self.transport_manager = Some(Box::new(TransportManagerImpl::default()));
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
                provisioner.initialize();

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
        if packet.get_direction() != PacketDestination::Host {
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
        packet.set_direction(PacketDestination::Host);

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
