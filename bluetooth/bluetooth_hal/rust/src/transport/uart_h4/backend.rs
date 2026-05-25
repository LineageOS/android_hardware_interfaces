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

//! Asynchronous H4 Transport Implementation.

#![allow(dead_code)]

use futures::future::BoxFuture;
use futures::stream::{BoxStream, StreamExt};
use std::fs::File;
use std::io;
use std::io::Write;
use std::os::fd::{AsFd, OwnedFd};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::Duration;
use tokio::io::unix::AsyncFd;
use tokio::sync::mpsc;
use tokio::task::JoinHandle;
use tokio_stream::wrappers::ReceiverStream;

use crate::hardware::{PowerControl, UartControl};
use crate::packet::Packet;
use crate::transport::backend::TransportBackend;
use crate::transport::hci_packet_rescuer::HciPacketRescuer;
use crate::transport::uart_h4::packetizer::H4Packetizer;
use crate::transport::{Result, TransportError, TransportType};
use crate::types::{BaudRate, HalState};

struct H4Controller<P, U> {
    uart_fd: OwnedFd,
    power_control: P,
    uart_control: U,
    is_lpm_resumed: bool,
}

impl<P: PowerControl, U: UartControl> H4Controller<P, U> {
    fn set_lpm_resumed(&mut self, resumed: bool) -> Result<()> {
        if self.is_lpm_resumed == resumed {
            return Ok(());
        }

        if resumed {
            // TODO(b/516412062): Acquire transport Wakelock (WakeSource::Transport)
            // if transport wakelock is enabled.
            self.power_control.resume_from_low_power_mode()
        } else {
            // TODO(b/516412062): Release transport Wakelock (WakeSource::Transport)
            // if transport wakelock was acquired.
            self.power_control.suspend_to_low_power_mode()
        }
        .map_err(|err| TransportError::HardwareError(err.to_string()))?;

        self.is_lpm_resumed = resumed;
        Ok(())
    }

    fn setup_lpm(&mut self) -> Result<()> {
        self.power_control
            .setup_low_power_mode()
            .map_err(|err| TransportError::HardwareError(err.to_string()))?;
        self.set_lpm_resumed(true)
    }

    fn teardown_lpm(&mut self) -> Result<()> {
        let _ = self.set_lpm_resumed(false);
        self.power_control
            .teardown_low_power_mode()
            .map_err(|err| TransportError::HardwareError(err.to_string()))
    }
}

struct H4Transmitter<P, U> {
    controller: H4Controller<P, U>,
    writer: File,
}

struct H4Receiver {
    reader_fd: OwnedFd,
    packetizer: H4Packetizer,
}

pub struct H4Transport<P: PowerControl + 'static, U: UartControl + 'static> {
    transmitter: Arc<Mutex<H4Transmitter<P, U>>>,
    // Holds the receiver resources until read() is called (taken lazily).
    receiver: Mutex<Option<H4Receiver>>,
    // Handle to the active read task to allow explicit cancellation/abortion.
    reader_task: Mutex<Option<JoinHandle<()>>>,
}

impl<P: PowerControl + 'static, U: UartControl + 'static> H4Transport<P, U> {
    pub fn new(
        power_control: P,
        uart_control: U,
        rescuer: Option<HciPacketRescuer>,
    ) -> Result<Self> {
        // Initial hardware reset/power off.
        let _ = power_control.set_power(false);

        // Power on hardware.
        power_control
            .set_power(true)
            .map_err(|err| TransportError::HardwareError(err.to_string()))?;

        // From this point forward, if any step fails, we must perform cleanup (power off).
        let uart_fd = match uart_control.open() {
            Ok(fd) => fd,
            Err(err) => {
                let _ = power_control.set_power(false);
                return Err(TransportError::HardwareError(err.to_string()));
            }
        };

        // Optional receiver wakelock configuration.
        if let Err(err) = power_control.config_receiver_wakelock_time(Duration::from_millis(1000)) {
            log::error!("Failed to configure receiver wakelock timeout threshold: {:?}", err);
        }

        let cloned_writer_fd = match uart_fd.try_clone() {
            Ok(fd) => fd,
            Err(err) => {
                let _ = uart_control.close();
                let _ = power_control.set_power(false);
                return Err(TransportError::IoError(err));
            }
        };

        let cloned_ctrl_fd = match uart_fd.try_clone() {
            Ok(fd) => fd,
            Err(err) => {
                let _ = uart_control.close();
                let _ = power_control.set_power(false);
                return Err(TransportError::IoError(err));
            }
        };

        let packetizer = rescuer.map(H4Packetizer::with_rescuer).unwrap_or_else(H4Packetizer::new);

        let transmitter = H4Transmitter {
            controller: H4Controller {
                uart_fd: cloned_ctrl_fd,
                power_control,
                uart_control,
                is_lpm_resumed: false,
            },
            writer: File::from(cloned_writer_fd),
        };

        let receiver = H4Receiver { reader_fd: uart_fd, packetizer };

        Ok(Self {
            transmitter: Arc::new(Mutex::new(transmitter)),
            receiver: Mutex::new(Some(receiver)),
            reader_task: Mutex::new(None),
        })
    }

    fn transmitter_channel(&self) -> MutexGuard<'_, H4Transmitter<P, U>> {
        self.transmitter.lock().unwrap_or_else(|err| err.into_inner())
    }
}

impl<P: PowerControl + 'static, U: UartControl + 'static> Drop for H4Transport<P, U> {
    fn drop(&mut self) {
        // Automatically shutdown hardware when the transport is dropped.
        self.shutdown_hardware();
    }
}

impl<P: PowerControl + 'static, U: UartControl + 'static> TransportBackend for H4Transport<P, U> {
    fn transport_type(&self) -> TransportType {
        TransportType::UartH4
    }

    fn shutdown_hardware(&self) {
        // Abort the background read task if it is running.
        let mut task_guard = self.reader_task.lock().unwrap_or_else(|err| err.into_inner());
        if let Some(task) = task_guard.take() {
            task.abort();
        }

        let mut transmitter = self.transmitter_channel();
        let ctrl = &mut transmitter.controller;

        let _ = ctrl.uart_control.close();
        let _ = ctrl.teardown_lpm();
        let _ = ctrl.power_control.set_power(false);
    }

    fn set_hci_router_busy(&self, _is_busy: bool) {}

    fn notify_hal_state_change(&self, hal_state: HalState) {
        let mut transmitter = self.transmitter_channel();
        let ctrl = &mut transmitter.controller;

        match hal_state {
            HalState::PreFirmwareDownload | HalState::FirmwareDownloadCompleted => {
                let _ =
                    ctrl.uart_control.update_baud_rate(ctrl.uart_fd.as_fd(), BaudRate::Rate115200);
            }
            HalState::FirmwareDownloading | HalState::FirmwareReady => {
                let _ =
                    ctrl.uart_control.update_baud_rate(ctrl.uart_fd.as_fd(), BaudRate::Rate3000000);
                if hal_state == HalState::FirmwareReady {
                    let _ = ctrl.setup_lpm();
                }
            }
            _ => {}
        }
    }

    fn write(&self, packet: Packet) -> BoxFuture<'_, Result<()>> {
        let transmitter_clone = self.transmitter.clone();
        Box::pin(async move {
            let mut transmitter = transmitter_clone.lock().unwrap_or_else(|err| err.into_inner());
            transmitter.controller.set_lpm_resumed(true)?;

            let header = [packet.get_type_byte()];
            transmitter.writer.write_all(&header).map_err(TransportError::IoError)?;
            transmitter.writer.write_all(packet.get_payload()).map_err(TransportError::IoError)?;

            // TODO(b/516412062): Spawn or reset a 500ms Tokio delay task (cooperative async
            // task) to automatically call set_lpm_resumed(false) upon inactivity to suspend
            // hardware and release the transport Wakelock.

            Ok(())
        })
    }

    fn read(&self) -> BoxStream<'static, Result<Packet>> {
        let mut guard = self.receiver.lock().unwrap_or_else(|err| err.into_inner());
        let Some(receiver_resources) = guard.take() else {
            log::warn!("H4Transport::read called but receiver is already active or closed.");
            return tokio_stream::pending().boxed();
        };

        let (packet_sender, packet_receiver) = mpsc::channel(64);

        // Wrap the raw OwnedFd in AsyncFd (requires running Tokio runtime context).
        let async_fd = match AsyncFd::new(receiver_resources.reader_fd) {
            Ok(fd) => fd,
            Err(err) => {
                let _ = packet_sender.try_send(Err(TransportError::IoError(err)));
                return ReceiverStream::new(packet_receiver).boxed();
            }
        };

        let task = tokio::spawn(async move {
            read_loop(async_fd, receiver_resources.packetizer, packet_sender).await;
        });

        let mut task_guard = self.reader_task.lock().unwrap_or_else(|err| err.into_inner());
        *task_guard = Some(task);

        ReceiverStream::new(packet_receiver).boxed()
    }
}

async fn read_loop(
    async_fd: AsyncFd<OwnedFd>,
    mut packetizer: H4Packetizer,
    sender: mpsc::Sender<Result<Packet>>,
) {
    const MAX_CHUNK_SIZE: usize = 64 * 1024;
    let mut chunk = vec![0u8; MAX_CHUNK_SIZE];

    loop {
        // 1. Wait for readability from the reactor.
        let mut guard = match async_fd.readable().await {
            Ok(read_guard) => read_guard,
            Err(err) => {
                log::error!("AsyncFd readable interest error: {:?}", err);
                let _ = sender.send(Err(TransportError::IoError(io::Error::from(err)))).await;
                break;
            }
        };

        // 2. Perform safe non-blocking read via nix.
        let read_res = guard.try_io(|inner| {
            nix::unistd::read(inner, &mut chunk).map_err(|err| io::Error::from(err))
        });

        match read_res {
            Ok(Ok(0)) => {
                log::info!("EOF reached on UART port");
                break;
            }
            Ok(Ok(bytes_read)) => {
                let mut parsed_packets = Vec::new();
                let slice = chunk.get(..bytes_read).unwrap_or(&[]);
                let res = packetizer.process_data(slice, |packet| {
                    parsed_packets.push(packet);
                });

                if let Err(err) = res {
                    log::error!("H4 packet parsing error: {:?}. Resetting packetizer.", err);
                    if sender.send(Err(err)).await.is_err() {
                        break;
                    }
                    packetizer.reset();
                }

                // Safely stream parsed packets to the receiver asynchronously
                // outside the sync closure.
                for packet in parsed_packets {
                    if sender.send(Ok(packet)).await.is_err() {
                        return; // Receiver dropped, terminate task.
                    }
                }
            }
            Ok(Err(err)) => {
                if err.kind() == io::ErrorKind::WouldBlock {
                    continue;
                }
                log::error!("UART non-blocking read error: {:?}", err);
                let _ = sender.send(Err(TransportError::IoError(err))).await;
                break;
            }
            Err(_would_block) => {
                // Reactor interest re-registered automatically.
                continue;
            }
        }
    }
}
