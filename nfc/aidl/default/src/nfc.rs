// Copyright 2023, The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

//! NFC Service implementation with NFC AIDL HAL (`INfc.aidl`)
//!
//! `INfc.aidl` only has blocking calls, but calls are called by multiple thread
//! so implementation should prepare calls from multiple thread.

use crate::nci;

use android_hardware_nfc::aidl::android::hardware::nfc::{
    INfc::INfcAsyncServer, INfcClientCallback::INfcClientCallback, NfcCloseType::NfcCloseType,
    NfcConfig::NfcConfig, NfcEvent::NfcEvent, NfcStatus::NfcStatus,
};
use async_trait::async_trait;
use binder::{DeathRecipient, IBinder, Interface, Strong};
use log::{debug, error, info};
use nix::sys::termios;
use pdl_runtime::Packet;
use std::path::Path;
use std::sync::Arc;
use tokio::fs::{File, OpenOptions};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::sync::{mpsc, Mutex};
use tokio::task::JoinSet;
const BUF_SIZE: usize = 1024;
const NCI_HEADER_SIZE: usize = 3;
const DBG: bool = true;

struct NfcClient {
    callback: Strong<dyn INfcClientCallback>,
    death_recipient: DeathRecipient,
}



#[derive(Default)]
enum NfcSession {
    #[default]
    Closed,
    Opened(NfcClient),
}

#[derive(Default)]
struct NfcHalConfig {
    dbg_logging: bool,
}

struct NfcServiceStatus {
    session: NfcSession,
}

impl NfcServiceStatus {


    fn ensure_opened(&self) -> binder::Result<&NfcClient> {
        match self.session {
            NfcSession::Opened(ref client) => Ok(client),
            _ => {
                error!("NFC isn't opened");
                Err(binder::Status::new_service_specific_error(NfcStatus::FAILED.0, None))
            }
        }
    }

    async fn close(&mut self) -> binder::Result<Option<Strong<dyn INfcClientCallback>>> {
        match self.session {
            NfcSession::Opened(ref mut client) => {
                let _ = client.callback.as_binder().unlink_to_death(&mut client.death_recipient);
                let callback = client.callback.clone();
                self.session = NfcSession::Closed;
                Ok(Some(callback))
            }
            _ => Err(binder::Status::new_service_specific_error(NfcStatus::FAILED.0, None)),
        }
    }
}

pub struct NfcService {
    _tasks: JoinSet<()>,
    status: Arc<Mutex<NfcServiceStatus>>,
    tx: mpsc::Sender<Vec<u8>>,
    config: Arc<Mutex<NfcHalConfig>>,
}

fn set_console_fd_raw(file: &File) {
    if nix::unistd::isatty(file).expect("Failed to check isatty") {
        let mut attrs = termios::tcgetattr(file).expect("Failed to get console attributes");
        termios::cfmakeraw(&mut attrs);
        termios::tcsetattr(file, termios::SetArg::TCSANOW, &attrs)
            .expect("Failed to set virtio-console to raw mode");

        let raw_attrs = termios::tcgetattr(file).expect("Failed to validate virtio-console mode");
        if attrs != raw_attrs {
            panic!("Failed to set virtio-console to raw mode. Only partially applied");
        }
    }
}

impl NfcService {
    pub async fn new(dev_path: &Path) -> NfcService {
        // Important notes:
        // - Must clone FD for writing and reading. Otherwise can't read data from host side.
        // - Must not be closed while HAL is running. Otherwise packet loss may happen.
        let writer = OpenOptions::new()
            .read(true)
            .write(true)
            .open(dev_path)
            .await
            .expect("Failed to open virtio-console device");

        // Make FD raw mode for sending raw bytes via console driver (virtio-console),
        set_console_fd_raw(&writer);

        // Must clone FD -- otherwise read may not get incoming data from host side.
        let mut reader =
            writer.try_clone().await.expect("Failed to prepare virtio-console device for reading");
        let mut tasks = JoinSet::new();
        let status = Arc::new(Mutex::new(NfcServiceStatus { session: Default::default() }));
        let status_clone = status.clone();
        let (tx, mut rx) = mpsc::channel::<Vec<u8>>(100);
        let mut writer_file = writer;
        tasks.spawn(async move {
            while let Some(data) = rx.recv().await {
                if let Err(e) = writer_file.write_all(&data).await {
                    error!("Failed to write to device: {e}");
                    break;
                }
            }
        });

        // Keep this task running forever to prevent packet loss. read_exact() may partially read
        // packets and dropped if cancelled.
        tasks.spawn(async move {
            let mut buf = [0_u8; BUF_SIZE];
            loop {
                reader
                    .read_exact(&mut buf[0..NCI_HEADER_SIZE])
                    .await
                    .expect("Failed to read from virtio-console device");
                let total_packet_length = (buf[2] as usize) + NCI_HEADER_SIZE;
                reader
                    .read_exact(&mut buf[NCI_HEADER_SIZE..total_packet_length])
                    .await
                    .expect("Failed to read from virtio-console device");

                info!("read sz={total_packet_length}");
                if let Err(e) = log_packet(&buf[0..total_packet_length]) {
                    debug!(
                        "+ Unidentified packet ({e:?}): bytes={:?}",
                        &buf[0..total_packet_length]
                    );
                }

                let callback = {
                    let status = status_clone.lock().await;
                    if let NfcSession::Opened(ref client) = status.session {
                        Some(client.callback.clone())
                    } else {
                        None
                    }
                };
                if let Some(callback) = callback {
                    if let Err(e) = callback.sendData(&buf[0..total_packet_length]) {
                        info!("Failed to send data callback. Maybe closed?: err={e:?}");
                    }
                } else {
                    info!("Nfc service is closed. Dropping incoming packets");
                }
            }
        });

        NfcService { _tasks: tasks, status, tx, config: Default::default() }
    }
}

fn log_packet(packet: &[u8]) -> Result<(), anyhow::Error> {
    if !DBG {
        return Ok(());
    }
    if packet.len() < 3 {
        return Err(anyhow::anyhow!("Packet too short to parse header: {} bytes", packet.len()));
    }
    let header = nci::PacketHeader::decode_full(&packet[0..3])?;
    match header.mt() {
        nci::MessageType::Data => {
            let packet = nci::DataPacket::decode_full(packet)?;
            debug!("+ Packet: {packet:?}");
        }
        _ => {
            let packet = nci::ControlPacket::decode_full(packet)?;
            debug!("+ Packet: {packet:?}");
        }
    }
    Ok(())
}

impl Interface for NfcService {}

#[async_trait]
impl INfcAsyncServer for NfcService {
    async fn open(&self, callback: &Strong<dyn INfcClientCallback>) -> binder::Result<()> {
        info!("open");

        let status_weak = Arc::downgrade(&self.status);
        let callback_clone = callback.clone();
        let mut death_recipient = DeathRecipient::new(move || {
            if let Some(status_arc) = status_weak.upgrade() {
                let mut status = status_arc.blocking_lock();
                if let NfcSession::Opened(ref client) = status.session {
                    if client.callback.as_binder() == callback_clone.as_binder() {
                        info!("Nfc service has died");
                        status.session = NfcSession::Closed;
                    }
                }
            }
        });
        callback.as_binder().link_to_death(&mut death_recipient)?;

        let old_callback = {
            let mut status = self.status.lock().await;
            let old_cb = match std::mem::replace(&mut status.session, NfcSession::Closed) {
                NfcSession::Opened(mut client) => {
                    let _ = client.callback.as_binder().unlink_to_death(&mut client.death_recipient);
                    Some(client.callback)
                }
                _ => None,
            };
            status.session =
                NfcSession::Opened(NfcClient { callback: callback.clone(), death_recipient });
            old_cb
        };

        if let Some(callback) = old_callback {
            let _ = callback.sendEvent(NfcEvent::CLOSE_CPLT, NfcStatus::OK);
        }

        match callback.sendEvent(NfcEvent::OPEN_CPLT, NfcStatus::OK) {
            Err(err) => {
                info!("Failed to send OPEN_CPLT event: {err}");
                Err(err)
            }
            _ => Ok(()),
        }
    }

    async fn close(&self, _close_type: NfcCloseType) -> binder::Result<()> {
        info!("close");

        let callback = {
            let mut status = self.status.lock().await;
            match status.session {
                NfcSession::Opened(_) => status.close().await?,
                _ => {
                    error!("NFC isn't opened");
                    return Err(binder::Status::new_service_specific_error(NfcStatus::FAILED.0, None));
                }
            }
        };
        if let Some(callback) = callback {
            tokio::spawn(async move {
                if let Err(e) = callback.sendEvent(NfcEvent::CLOSE_CPLT, NfcStatus::OK) {
                    info!("Failed to send CLOSE_CPLT event: {e}");
                }
            });
        }
        Ok(())
    }

    async fn coreInitialized(&self) -> binder::Result<()> {
        info!("coreInitialized");
        let callback = {
            let status = self.status.lock().await;
            let client = status.ensure_opened()?;
            client.callback.clone()
        };
        match callback.sendEvent(NfcEvent::POST_INIT_CPLT, NfcStatus::OK) {
            Err(err) => {
                info!("Failed to send POST_INIT_CPLT event: {err}");
                Err(err)
            }
            _ => Ok(()),
        }
    }

    async fn factoryReset(&self) -> binder::Result<()> {
        info!("factoryReset");
        let _status = self.status.lock().await;
        // No-op
        Ok(())
    }

    async fn getConfig(&self) -> binder::Result<NfcConfig> {
        info!("getConfig");
        let _status = self.status.lock().await;
        // TODO: read config from libnfc-hal.conf (/apex/<name>/etc)
        Ok(NfcConfig {
            nfaPollBailOutMode: true,
            maxIsoDepTransceiveLength: 0xFEFF,
            defaultOffHostRoute: 0x81_u8 as i8,
            defaultOffHostRouteFelica: 0x81_u8 as i8,
            defaultSystemCodeRoute: 0x00,
            defaultSystemCodePowerState: 0x3B,
            defaultRoute: 0x00,
            offHostRouteUicc: vec![0x81],
            offHostRouteEse: vec![0x81],
            defaultIsoDepRoute: 0x81_u8 as i8,
            nfaProprietaryCfg: Default::default(),
            ..Default::default()
        })
    }

    async fn powerCycle(&self) -> binder::Result<()> {
        info!("powerCycle");
        let callback = {
            let status = self.status.lock().await;
            let client = status.ensure_opened()?;
            client.callback.clone()
        };
        match callback.sendEvent(NfcEvent::OPEN_CPLT, NfcStatus::OK) {
            Err(err) => {
                info!("Failed to send OPEN_CPLT event: {err}");
                Err(err)
            }
            _ => Ok(()),
        }
    }

    async fn preDiscover(&self) -> binder::Result<()> {
        info!("preDiscover");
        let callback = {
            let status = self.status.lock().await;
            let client = status.ensure_opened()?;
            client.callback.clone()
        };
        match callback.sendEvent(NfcEvent::PRE_DISCOVER_CPLT, NfcStatus::OK) {
            Err(err) => {
                info!("Failed to send PRE_DISCOVER_CPLT event: {err}");
                Err(err)
            }
            _ => Ok(()),
        }
    }

    async fn write(&self, data: &[u8]) -> binder::Result<i32> {
        info!("write, sz={}", data.len());
        {
            let status = self.status.lock().await;
            status.ensure_opened()?;
        }
        match self.tx.try_send(data.to_vec()) {
            Ok(()) => {}
            Err(mpsc::error::TrySendError::Full(_)) => {
                error!("Write queue full");
                return Err(binder::Status::new_service_specific_error(NfcStatus::FAILED.0, None));
            }
            Err(mpsc::error::TrySendError::Closed(_)) => {
                error!("Write queue closed (writer task exited)");
                return Err(binder::Status::new_service_specific_error(NfcStatus::FAILED.0, None));
            }
        }

        if let Err(e) = log_packet(data) {
            debug!("+ Unidentified packet ({e:?}): bytes={data:?}");
        }

        Ok(data.len().try_into().unwrap())
    }

    async fn setEnableVerboseLogging(&self, enable: bool) -> binder::Result<()> {
        info!("setEnableVerboseLogging");
        let mut config = self.config.lock().await;
        config.dbg_logging = enable;
        Ok(())
    }

    async fn isVerboseLoggingEnabled(&self) -> binder::Result<bool> {
        info!("isVerboseLoggingEnabled");
        let config = self.config.lock().await;
        Ok(config.dbg_logging)
    }

    async fn controlGranted(&self) -> binder::Result<NfcStatus> {
        info!("controlGranted");
        Ok(NfcStatus::OK)
    }
}
