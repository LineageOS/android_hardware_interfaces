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

//! RootCanal Transport Implementation for Cuttlefish.

use futures::future::BoxFuture;
use futures::stream::{BoxStream, StreamExt};
use std::fs::{File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::fd::OwnedFd;
use std::sync::{Arc, Mutex};
use tokio::io::unix::AsyncFd;
use tokio::sync::mpsc;
use tokio::task::JoinHandle;
use tokio_stream::wrappers::ReceiverStream;

use crate::hal::HalSystem;
use crate::packet::Packet;
use crate::transport::backend::TransportBackend;
use crate::transport::packetizer::H4Packetizer;
use crate::transport::{Result, TransportError, TransportType};
use crate::types::HalState;

fn make_raw(file: &File) -> io::Result<()> {
    use nix::sys::termios::*;
    let mut attrs = tcgetattr(file)?;
    cfmakeraw(&mut attrs);
    tcsetattr(file, SetArg::TCSANOW, &attrs)?;
    Ok(())
}

fn clear(file: &File) -> io::Result<()> {
    use nix::fcntl::*;
    let mut flags = OFlag::from_bits_truncate(fcntl(file, FcntlArg::F_GETFL)?);

    flags.insert(OFlag::O_NONBLOCK);
    fcntl(file, FcntlArg::F_SETFL(flags))?;

    let mut data = [0u8; 4096];
    loop {
        match (&*file).read(&mut data) {
            Ok(0) => break,
            Ok(_) => continue,
            Err(err) if err.kind() == io::ErrorKind::WouldBlock => break,
            Err(err) => return Err(err),
        }
    }

    Ok(())
}

const DEFAULT_ROOT_CANAL_PATH: &str = "/dev/hvc5";

pub struct RootCanalTransport {
    system: Arc<HalSystem>,
    writer: Arc<Mutex<File>>,
    reader_fd: Mutex<Option<OwnedFd>>,
    reader_task: Mutex<Option<JoinHandle<()>>>,
}

impl RootCanalTransport {
    pub fn new(system: Arc<HalSystem>) -> Result<Self> {
        Self::with_path(system, DEFAULT_ROOT_CANAL_PATH)
    }

    pub fn with_path(system: Arc<HalSystem>, path: &str) -> Result<Self> {
        let reader_file =
            OpenOptions::new().read(true).write(false).create(false).open(path).map_err(|err| {
                TransportError::HardwareError(format!("Failed to open reader {path}: {err}"))
            })?;

        let writer_file =
            OpenOptions::new().write(true).create(false).open(path).map_err(|err| {
                TransportError::HardwareError(format!("Failed to open writer {path}: {err}"))
            })?;

        make_raw(&reader_file).map_err(|err| {
            TransportError::HardwareError(format!("make_raw failed on reader: {err}"))
        })?;
        make_raw(&writer_file).map_err(|err| {
            TransportError::HardwareError(format!("make_raw failed on writer: {err}"))
        })?;

        clear(&reader_file)
            .map_err(|err| TransportError::HardwareError(format!("clear failed: {err}")))?;

        let reader_fd: OwnedFd = reader_file.into();

        Ok(Self {
            system,
            writer: Arc::new(Mutex::new(writer_file)),
            reader_fd: Mutex::new(Some(reader_fd)),
            reader_task: Mutex::new(None),
        })
    }

    pub fn system(&self) -> &Arc<HalSystem> {
        &self.system
    }

    pub fn subscribe_read_stream(&self) -> BoxStream<'static, Result<Packet>> {
        let (packet_sender, packet_receiver) = mpsc::channel::<Result<Packet>>(128);

        let reader_fd = {
            let mut guard = self.reader_fd.lock().unwrap_or_else(|err| err.into_inner());
            guard.take()
        };

        let Some(reader_fd) = reader_fd else {
            log::error!("RootCanalTransport read stream already subscribed or unavailable");
            let _ = packet_sender.try_send(Err(TransportError::HardwareError(
                "Read stream already subscribed".into(),
            )));
            return ReceiverStream::new(packet_receiver).boxed();
        };

        let async_fd = match AsyncFd::new(reader_fd) {
            Ok(fd) => fd,
            Err(err) => {
                let _ = packet_sender.try_send(Err(TransportError::IoError(err)));
                return ReceiverStream::new(packet_receiver).boxed();
            }
        };

        let packetizer = H4Packetizer::new();
        let task = tokio::spawn(async move {
            read_loop(async_fd, packetizer, packet_sender).await;
        });

        let mut task_guard = self.reader_task.lock().unwrap_or_else(|err| err.into_inner());
        *task_guard = Some(task);

        ReceiverStream::new(packet_receiver).boxed()
    }
}

impl TransportBackend for RootCanalTransport {
    fn transport_type(&self) -> TransportType {
        TransportType::RootCanal
    }

    fn shutdown_hardware(&self) {
        if let Ok(mut guard) = self.reader_task.lock() {
            if let Some(task) = guard.take() {
                task.abort();
            }
        }
    }

    fn set_hci_router_busy(&self, _is_busy: bool) {}

    fn notify_hal_state_change(&self, _hal_state: HalState) {}

    fn write(&self, packet: Packet) -> BoxFuture<'_, Result<()>> {
        Box::pin(async move {
            let mut writer =
                self.writer.lock().map_err(|err| TransportError::HardwareError(err.to_string()))?;

            let header = [packet.get_type_byte()];
            writer.write_all(&header).map_err(TransportError::IoError)?;
            writer.write_all(packet.get_payload()).map_err(TransportError::IoError)?;
            writer.flush().map_err(TransportError::IoError)?;
            Ok(())
        })
    }

    fn read(&self) -> BoxStream<'static, Result<Packet>> {
        self.subscribe_read_stream()
    }
}

impl Drop for RootCanalTransport {
    fn drop(&mut self) {
        self.shutdown_hardware();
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
        let mut guard = match async_fd.readable().await {
            Ok(read_guard) => read_guard,
            Err(err) => {
                log::error!("RootCanal AsyncFd readable error: {:?}", err);
                let _ = sender.send(Err(TransportError::IoError(io::Error::from(err)))).await;
                break;
            }
        };

        let read_res =
            guard.try_io(|inner| nix::unistd::read(inner, &mut chunk).map_err(io::Error::from));

        match read_res {
            Ok(Ok(0)) => {
                log::info!("EOF reached on RootCanal serial port");
                break;
            }
            Ok(Ok(bytes_read)) => {
                let mut parsed_packets = Vec::new();
                let slice = chunk.get(..bytes_read).unwrap_or(&[]);
                let res = packetizer.process_data(slice, |packet| {
                    parsed_packets.push(packet);
                });

                for packet in parsed_packets {
                    if sender.send(Ok(packet)).await.is_err() {
                        return;
                    }
                }

                if let Err(err) = res {
                    log::error!("RootCanal H4 packet parsing error: {:?}. Resetting.", err);
                    if sender.send(Err(err)).await.is_err() {
                        break;
                    }
                    packetizer.reset();
                }
            }
            Ok(Err(ref err)) if err.kind() == io::ErrorKind::WouldBlock => {
                continue;
            }
            Ok(Err(err)) => {
                log::error!("RootCanal read error: {:?}", err);
                let _ = sender.send(Err(TransportError::IoError(err))).await;
                break;
            }
            Err(_would_block) => {
                continue;
            }
        }
    }
}
