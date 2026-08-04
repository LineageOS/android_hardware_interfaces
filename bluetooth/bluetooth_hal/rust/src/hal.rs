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

//! Primary Bluetooth HAL Lifecycle Owner and System Infrastructure Context.

use crate::chip::ChipProvisionerFactory;
use crate::hci::BluetoothHci;
use crate::router::{RouterActor, RouterHandle, RouterSystemHandle};
use crate::system::timer::TimerManager;
use crate::transport::{FactoryFn, TransportManager, TransportManagerImpl, TransportType};

use std::io;
use std::sync::Arc;

/// Infrastructure context holding shared hardware utilities.
pub struct HalSystem {
    timer_manager: Arc<TimerManager>,
    // TODO(b/516412062): Add Wakelock and PowerManager
}

impl HalSystem {
    /// Creates a new `HalSystem` infrastructure context.
    pub fn new() -> io::Result<Self> {
        let timer_manager = Arc::new(TimerManager::new()?);
        Ok(Self { timer_manager })
    }

    /// Returns a reference to the system `TimerManager`.
    pub fn timer(&self) -> &Arc<TimerManager> {
        &self.timer_manager
    }
}

/// Standard interface for custom HAL clients, transports, and provisioners.
pub trait Client: Send + Sync {
    /// Called during HAL start to inject the HalSystem context and RouterHandle.
    fn attach_hal(&mut self, sys: &Arc<HalSystem>, router: &RouterHandle);
}

/// Builder for constructing and configuring `BluetoothHal` instances.
pub struct BluetoothHalBuilder {
    system: Arc<HalSystem>,
    chip_factory: Option<ChipProvisionerFactory>,
    transport_manager: TransportManagerImpl,
    clients: Vec<Box<dyn Client>>,
}

impl BluetoothHalBuilder {
    /// Creates a new `BluetoothHalBuilder` with default `HalSystem` context.
    pub fn new() -> io::Result<Self> {
        let system = Arc::new(HalSystem::new()?);
        let transport_manager =
            TransportManagerImpl::new(Arc::clone(&system), vec![TransportType::Default]);
        Ok(Self { system, chip_factory: None, transport_manager, clients: Vec::new() })
    }

    /// Sets the chip provisioner factory. Overwrites any previously set provisioner.
    pub fn with_chip_provisioner(mut self, factory: ChipProvisionerFactory) -> Self {
        self.chip_factory = Some(factory);
        self
    }

    /// Registers a factory for a specific `TransportType`.
    pub fn with_transport_factory(
        mut self,
        transport_type: TransportType,
        factory: FactoryFn,
    ) -> Self {
        self.transport_manager.register_transport_factory(transport_type, factory);
        self
    }

    /// Adds a client to be initialized on HAL startup.
    pub fn with_client(mut self, client: Box<dyn Client>) -> Self {
        self.clients.push(client);
        self
    }

    /// Builds the `BluetoothHal` daemon instance.
    pub fn build(self) -> io::Result<BluetoothHal> {
        Ok(BluetoothHal {
            system: self.system,
            router: None,
            system_router: None,
            transport_manager: Some(Box::new(self.transport_manager)),
            chip_factory: self.chip_factory,
            clients: self.clients,
            is_started: false,
        })
    }
}

/// Top-level HAL daemon instance managing system lifecycle.
pub struct BluetoothHal {
    system: Arc<HalSystem>,
    router: Option<RouterHandle>,
    system_router: Option<RouterSystemHandle>,
    transport_manager: Option<Box<dyn TransportManager>>,
    chip_factory: Option<ChipProvisionerFactory>,
    clients: Vec<Box<dyn Client>>,
    is_started: bool,
}

impl BluetoothHal {
    /// Returns a new `BluetoothHalBuilder` for configuration.
    pub fn builder() -> io::Result<BluetoothHalBuilder> {
        BluetoothHalBuilder::new()
    }

    /// Returns a reference to the shared `HalSystem` context.
    pub fn system(&self) -> &Arc<HalSystem> {
        &self.system
    }

    /// Returns a reference to the `RouterHandle` if started.
    pub fn router(&self) -> Option<&RouterHandle> {
        self.router.as_ref()
    }

    /// Creates a new `BluetoothHci` client bound to this HAL instance.
    pub fn create_hci(&self) -> Option<BluetoothHci> {
        if let (Some(router), Some(system_router)) = (&self.router, &self.system_router) {
            Some(BluetoothHci::new(Arc::clone(&self.system), router.clone(), system_router.clone()))
        } else {
            None
        }
    }

    /// Single unified entrypoint that starts system tasks and initializes hardware/provisioning.
    pub async fn start(&mut self) -> bool {
        if self.is_started {
            log::warn!("BluetoothHal is already started");
            return true;
        }

        let (router, system_router) = RouterActor::spawn(Arc::clone(&self.system));

        if let Some(manager) = self.transport_manager.take() {
            system_router.set_transport_manager(manager).await;
        }

        if let Some(factory) = self.chip_factory.take() {
            system_router.set_chip_provisioner(factory).await;
        }

        for client in &mut self.clients {
            client.attach_hal(&self.system, &router);
        }

        self.router = Some(router);
        let success = system_router.initialize().await;
        self.system_router = Some(system_router);
        self.is_started = success;

        if success {
            let registered = self.register_service();
            if registered {
                #[cfg(all(target_os = "android", not(test)))]
                binder::ProcessState::join_thread_pool();
            }
            return registered;
        }

        false
    }

    #[cfg(all(target_os = "android", not(test)))]
    fn register_service(&self) -> bool {
        use android_hardware_bluetooth::aidl::android::hardware::bluetooth::IBluetoothHci::{
            BnBluetoothHci, BpBluetoothHci, IBluetoothHci,
        };
        use binder::{BinderFeatures, ProcessState};
        use bluetooth_offload_a2dp_hci::A2dpModuleBuilder;
        use bluetooth_offload_hal::HciProxy;
        use bluetooth_offload_leaudio_hci::LeAudioModuleBuilder;

        let Some(hci) = self.create_hci() else {
            log::error!("Failed to create BluetoothHci client for service registration");
            return false;
        };

        let proxy = crate::hci::offload_proxy::OffloadHciProxy::new(hci);
        ProcessState::set_thread_pool_max_thread_count(0);
        ProcessState::start_thread_pool();

        let service_descriptor = format!("{}/default", BpBluetoothHci::get_descriptor());
        let hci_binder = BnBluetoothHci::new_binder(
            HciProxy::new(
                vec![Box::new(LeAudioModuleBuilder {}), Box::new(A2dpModuleBuilder {})],
                proxy,
            ),
            BinderFeatures::default(),
        );

        log::info!("Registering IBluetoothHci binder service: {service_descriptor}");
        if let Err(e) = binder::add_service(&service_descriptor, hci_binder.as_binder()) {
            log::error!("Failed to register IBluetoothHci binder service: {e:?}");
            return false;
        }
        true
    }

    #[cfg(not(all(target_os = "android", not(test))))]
    fn register_service(&self) -> bool {
        true
    }
}

/// Creates a new `BluetoothHalBuilder`.
pub fn builder() -> io::Result<BluetoothHalBuilder> {
    BluetoothHalBuilder::new()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chip::{DefaultChipProvisioner, MockChipProvisioner};
    use crate::transport::backend::MockTransportBackend;
    use std::sync::atomic::{AtomicBool, Ordering};

    struct TestClient {
        initialized: Arc<AtomicBool>,
    }

    impl Client for TestClient {
        fn attach_hal(&mut self, _sys: &Arc<HalSystem>, _router: &RouterHandle) {
            self.initialized.store(true, Ordering::SeqCst);
        }
    }

    fn create_mock_transport_factory() -> FactoryFn {
        Arc::new(|_sys| {
            let mut backend = MockTransportBackend::new();
            backend.expect_transport_type().returning(|| TransportType::Default);
            backend.expect_shutdown_hardware().returning(|| ());
            backend.expect_notify_hal_state_change().returning(|_| ());
            backend.expect_set_hci_router_busy().returning(|_| ());
            backend.expect_read().returning(|| Box::pin(futures::stream::empty()));
            backend.expect_write().returning(|_| Box::pin(async { Ok(()) }));
            Ok(Box::new(backend))
        })
    }

    #[tokio::test]
    async fn test_hal_system_new_creates_timer_manager() {
        let system = HalSystem::new().expect("Failed to create HalSystem");
        let timer = system.timer().create();
        assert_eq!(timer.is_scheduled(), false);
    }

    #[tokio::test]
    async fn test_bluetooth_hal_builder_configuration() {
        let chip_factory: ChipProvisionerFactory =
            Arc::new(|| Arc::new(DefaultChipProvisioner::new()));
        let client_initialized = Arc::new(AtomicBool::new(false));
        let client = TestClient { initialized: Arc::clone(&client_initialized) };

        let mut hal = BluetoothHal::builder()
            .expect("Failed to create builder")
            .with_chip_provisioner(chip_factory.clone())
            .with_transport_factory(TransportType::Default, create_mock_transport_factory())
            .with_client(Box::new(client))
            .build()
            .expect("Failed to build HAL");

        assert_eq!(hal.start().await, true);
        assert_eq!(client_initialized.load(Ordering::SeqCst), true);
    }

    #[tokio::test]
    async fn test_bluetooth_hal_configuration_and_start() {
        let chip_factory: ChipProvisionerFactory =
            Arc::new(|| Arc::new(DefaultChipProvisioner::new()));
        let client_initialized = Arc::new(AtomicBool::new(false));
        let client = TestClient { initialized: Arc::clone(&client_initialized) };

        let mut hal = BluetoothHal::builder()
            .expect("Failed to create builder")
            .with_chip_provisioner(chip_factory.clone())
            .with_transport_factory(TransportType::Default, create_mock_transport_factory())
            .with_client(Box::new(client))
            .build()
            .expect("Failed to build HAL");

        assert_eq!(hal.router().is_none(), true);
        assert_eq!(hal.start().await, true);
        assert_eq!(hal.router().is_some(), true);
        assert_eq!(client_initialized.load(Ordering::SeqCst), true);
    }

    #[tokio::test]
    async fn test_bluetooth_hal_double_start_is_noop() {
        let chip_factory: ChipProvisionerFactory = Arc::new(|| {
            let mut mock_prov = MockChipProvisioner::new();
            mock_prov.expect_initialize().returning(|_, _| ());
            mock_prov.expect_pre_firmware_download().returning(|| Box::pin(async { true }));
            mock_prov.expect_firmware_downloading().returning(|| Box::pin(async { true }));
            mock_prov.expect_firmware_download_completed().returning(|| Box::pin(async { true }));
            mock_prov.expect_firmware_ready().returning(|| Box::pin(async { true }));
            mock_prov.expect_bt_chip_ready().returning(|| Box::pin(async { true }));
            mock_prov.expect_reset_firmware().returning(|| Box::pin(async { true }));
            mock_prov.expect_stop().returning(|| ());
            Arc::new(mock_prov)
        });
        let mut hal = BluetoothHal::builder()
            .expect("Failed to create builder")
            .with_chip_provisioner(chip_factory)
            .with_transport_factory(TransportType::Default, create_mock_transport_factory())
            .build()
            .expect("Failed to build HAL");

        assert_eq!(hal.start().await, true);
        assert_eq!(hal.start().await, true);
    }
}
