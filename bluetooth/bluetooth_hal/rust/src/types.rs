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

use crate::hal_enum;

pub struct Property;

impl Property {
    // Config properties.
    pub const BQR_EVENT_MASK: &'static str = "persist.bluetooth.bqr.event_mask";
    pub const A2DP_OFFLOAD_CAP: &'static str = "persist.bluetooth.a2dp_offload.cap";
    pub const OPUS_ENABLED: &'static str = "persist.bluetooth.opus.enabled";
    pub const FINDER_ENABLE: &'static str = "persist.bluetooth.finder.enable";
    pub const LDAC_DEFAULT_QUALITY_MODE: &'static str =
        "persist.bluetooth.a2dp_ldac.default_quality_mode";
    pub const TRANSPORT_FALLBACK_ENABLED: &'static str = "bluetooth.transport.fallback";
    pub const IS_ACCELERATED_BT_ON_ENABLED: &'static str =
        "persist.bluetooth.accelerate.bt.on.enabled";
    pub const PRODUCT_NAME: &'static str = "ro.product.name";
    pub const BUILD_TYPE: &'static str = "ro.build.type";
    pub const SHUT_DOWN_ACTION: &'static str = "sys.shutdown.requested";
    pub const CS_CONFIG_FILE: &'static str = "persist.vendor.bluetooth.cs_config_path";

    // Transport properties.
    pub const UART_PATH_OVERRIDE: &'static str = "persist.vendor.bluetooth.uart_path_override";
    pub const BT_SNOOP_LOG_MODE: &'static str = "persist.bluetooth.btsnooplogmode";
    pub const LAST_UART_PATH: &'static str = "bluetooth.uart.last_uart_path";

    // Vendor logging properties.
    pub const BT_SNOOP_MAX_PACKETS_PER_FILE_PROPERTY: &'static str =
        "persist.bluetooth.vendor.btsnoopsize";
    pub const BT_VENDOR_SNOOP_ENABLED_PROPERTY: &'static str = "persist.bluetooth.vendor.btsnoop";

    // Extension properties.
    pub const HR_MODE_PROPERTY: &'static str = "persist.bluetooth.hr_mode";
    pub const THREAD_DISPATCHER_SOCKET_MODE: &'static str =
        "persist.bluetooth.thread_dispatcher.socket_mode";
    pub const CHANNEL_SOUNDING_CHANG_ALGO_CONFIG: &'static str =
        "bluetooth.vendor.cs.change_algo_config";
    pub const CHANNEL_SOUNDING_VENDOR_SPECIFIC_FIRST_DATA_BYTE: &'static str =
        "bluetooth.vendor.cs.vendor_specific_data_byte_1";
}

/// HAL States
#[hal_enum(u8)]
#[derive(Default)]
pub enum HalState {
    // Initial state, HAL is not yet started.
    #[default]
    Shutdown = 0,
    // HAL service is initially started.
    Init = 1,
    // HAL is about to start firmware download.
    PreFirmwareDownload = 2,
    // Firmware is currently being downloaded.
    FirmwareDownloading = 3,
    // Firmware download is complete, ready to be loaded into RAM.
    FirmwareDownloadCompleted = 4,
    // Firmware is loaded into RAM, ready for initialization.
    FirmwareReady = 5,
    // All preparatory work is complete, Bluetooth chip is ready.
    BtChipReady = 6,
    // HAL is running with Bluetooth enabled.
    Running = 7,
}

/// HCI UART transport packet types (refer to Bluetooth Core Specification,
/// Volume 4, Part A, Section 2).
#[hal_enum(u8)]
#[derive(Default)]
pub enum HciPacketType {
    #[default]
    Unknown = 0x00,
    Command = 0x01,
    AclData = 0x02,
    ScoData = 0x03,
    Event = 0x04,
    IsoData = 0x05,
    ThreadData = 0x70, // Vendor-specific
    HdlcData = 0x7e,   // Vendor-specific
}

#[hal_enum(u8)]
pub enum PacketDestination {
    None = 0,
    Controller = 1,
    Host = 2,
}

#[hal_enum(u8)]
pub enum PacketSource {
    None = 0,
    Controller = 1,
    Stack = 2,
    Client = 3,
}

#[hal_enum(i32)]
pub enum MonitorMode {
    None = 0,
    Monitor = 1,
    Intercept = 2,
    Bypass = 100,
}

pub struct HciConstants;

impl HciConstants {
    // 1. Preamble includes bytes after the HCI packet type and ends at the
    // parameter total length.
    // 2. All offset constants below are indexed from the start of the payload.

    // Two bytes for opcode, and one byte for parameter length (refer to
    // Bluetooth Core Specification 5.4, Volume 4, Part E, Section 5.4.1).
    pub const HCI_COMMAND_PREAMBLE_SIZE: usize = 3;
    pub const HCI_COMMAND_OPCODE_OFFSET: usize = 0;
    pub const HCI_COMMAND_LENGTH_OFFSET: usize = 2;

    // Two bytes are allocated for the handle and two bytes for the data length
    // (refer to Bluetooth Core Specification 5.4, Volume 4, Part E,
    // Section 5.4.2).
    pub const HCI_ACL_PREAMBLE_SIZE: usize = 4;
    pub const HCI_ACL_LENGTH_OFFSET: usize = 2;

    // This structure consists of 2 bytes for the handle and 1 byte for the data
    // length, as defined in Bluetooth Core Specification 5.4, Volume 4, Part E,
    // section 5.4.3.
    pub const HCI_SCO_PREAMBLE_SIZE: usize = 3;
    pub const HCI_SCO_LENGTH_OFFSET: usize = 2;

    // One byte for the event code and one byte for the parameter length (refer
    // to Bluetooth Core Specification 5.4, Volume 4, Part E, Section 5.4.4).
    pub const HCI_EVENT_PREAMBLE_SIZE: usize = 2;
    pub const HCI_EVENT_CODE_OFFSET: usize = 0;
    pub const HCI_EVENT_LENGTH_OFFSET: usize = 1;
    pub const HCI_BLE_EVENT_SUB_CODE_OFFSET: usize = 2;

    // Two bytes are allocated for the handle and flags, and two bytes for the
    // data length (refer to Bluetooth Core Specification 5.4, Volume 4, Part E,
    // Section 5.4.5).
    pub const HCI_ISO_PREAMBLE_SIZE: usize = 4;
    pub const HCI_ISO_LENGTH_OFFSET: usize = 2;

    // Two bytes are reserved and two bytes are allocated for the data length.
    pub const HCI_THREAD_PREAMBLE_SIZE: usize = 4;
    pub const HCI_THREAD_LENGTH_OFFSET: usize = 2;

    pub const HCI_PREAMBLE_SIZE_MAX: usize = Self::HCI_ACL_PREAMBLE_SIZE;

    // Command Complete Event Specific Constants.
    pub const HCI_COMMAND_COMPLETE_RESULT_OFFSET: usize = 5;
    pub const HCI_COMMAND_COMPLETE_COMMAND_OPCODE_OFFSET: usize = 3;

    // Command Status Event Specific Constants.
    pub const HCI_COMMAND_STATUS_RESULT_OFFSET: usize = 2;
    pub const HCI_COMMAND_STATUS_COMMAND_OPCODE_OFFSET: usize = 4;

    // BQR Events Constants.
    pub const HCI_BQR_EVENT_SUB_CODE_OFFSET: usize = 2;
    pub const HCI_BQR_REPORT_ID_OFFSET: usize = 3;

    // Vendor Specific Event Constants.
    pub const HCI_VENDOR_SPECIFIC_EVENT_SUB_CODE_OFFSET: usize = 2;

    pub fn get_preamble_size(packet_type: HciPacketType) -> usize {
        match packet_type {
            HciPacketType::Command => Self::HCI_COMMAND_PREAMBLE_SIZE,
            HciPacketType::AclData => Self::HCI_ACL_PREAMBLE_SIZE,
            HciPacketType::ScoData => Self::HCI_SCO_PREAMBLE_SIZE,
            HciPacketType::Event => Self::HCI_EVENT_PREAMBLE_SIZE,
            HciPacketType::IsoData => Self::HCI_ISO_PREAMBLE_SIZE,
            HciPacketType::ThreadData => Self::HCI_THREAD_PREAMBLE_SIZE,
            _ => 0,
        }
    }

    pub fn get_packet_length_offset(packet_type: HciPacketType) -> usize {
        match packet_type {
            HciPacketType::Command => Self::HCI_COMMAND_LENGTH_OFFSET,
            HciPacketType::AclData => Self::HCI_ACL_LENGTH_OFFSET,
            HciPacketType::ScoData => Self::HCI_SCO_LENGTH_OFFSET,
            HciPacketType::Event => Self::HCI_EVENT_LENGTH_OFFSET,
            HciPacketType::IsoData => Self::HCI_ISO_LENGTH_OFFSET,
            HciPacketType::ThreadData => Self::HCI_THREAD_LENGTH_OFFSET,
            _ => 0,
        }
    }
}

// Event codes as defined in Bluetooth Core Specification 5.4 Volume 4,
// Part E, section 7.7.
#[hal_enum(u8)]
pub enum EventCode {
    ConnectionComplete = 0x03,
    ConnectionRequest = 0x04,
    DisconnectionComplete = 0x05,
    ReadRemoteVersionInformationComplete = 0x0c,
    QosSetupComplete = 0x0d,
    CommandComplete = 0x0e,
    CommandStatus = 0x0f,
    RoleChange = 0x12,
    NumberOfCompletedPackets = 0x13,
    ModeChange = 0x14,
    LinkKeyRequest = 0x17,
    MaxSlotsChange = 0x1b,
    ReadRemoteExtendedFeaturesComplete = 0x23,
    SniffSubrating = 0x2e,
    EncryptionKeyRefreshComplete = 0x30,
    LinkSupervisionTimeoutChanged = 0x38,
    EnhancedFlushComplete = 0x39,
    BleMeta = 0x3e,
    VendorSpecific = 0xff,
}

#[hal_enum(u8)]
pub enum GoogleEventSubCode {
    ControllerDebugInfo = 0x57,
    BqrEvent = 0x58,
}

#[hal_enum(u8)]
pub enum BleMetaEventSubCode {
    // SubCode of BLE Meta Events as defined in Bluetooth Core Specification 6.0
    // Volume 4, Part E, section 7.7.65.
    ConnectionComplete = 0x01,
    EnhancedConnectionCompleteV1 = 0x0a,
    EnhancedConnectionCompleteV2 = 0x29,
}

#[hal_enum(u16)]
pub enum CommandOpCode {
    // Command opcodes as defined in Bluetooth Core Specification 5.4 Volume 4,
    // Part E, section 7.
    SetEventMask = 0x0c01,
    HciReset = 0x0c03,
    LoopbackMode = 0x1802,
    LeSetExtendedScanParam = 0x2041,
    LeScanEnable = 0x2042,
    LeExtCreateConnection = 0x2043,
    CreateConnection = 0x0405,
    Disconnection = 0x0406,
    VendorSpecific = 0xfc00,
    // Vendor command opcodes defined by Google
    GoogleVendorCapability = 0xfd53,
    GoogleDebugInfo = 0xfd5b,
}

#[hal_enum(u8)]
pub enum EventResultCode {
    Success = 0x00,
    Failure = 0xff,
}

/// BaudRate defines the various UART baud rates that the BT HAL must support.
#[hal_enum(i32)]
pub enum BaudRate {
    Rate115200 = 115200,
    Rate3000000 = 3000000,
    Rate4000000 = 4000000,
    Rate6000000 = 6000000,
    Rate9600000 = 9600000,
}

pub mod thread {
    pub const INVALID_FILE_DESCRIPTOR: i32 = -1;
    // Maximum Spinel payload size
    pub const RADIO_SPINEL_RX_FRAME_BUFFER_SIZE: u16 = 0x2000;
    // Spinel command Hardware reset size
    pub const HARDWARE_RESET_COMMAND_SIZE: u8 = 0x03;
    // Socket specific header
    pub const SOCKET_SPECIFIC_HEADER: u8 = 0x40;
    // Spinel header
    pub const SPINEL_HEADER: u8 = 0x80;
    // Command Type
    pub const THREAD_COMMAND_RESET: u8 = 0x01;
    // Sub command Type
    pub const THREAD_COMMAND_RESET_HARDWARE: u8 = 0x04;
    pub const THREAD_DISPATCHER_FOLDER_PATH: &'static str = "/data/vendor/bluetooth";
    pub const THREAD_DISPATCHER_SOCKET_PATH: &'static str =
        "/data/vendor/bluetooth/thread_dispatcher_socket";
}

pub mod transport {
    use crate::hal_enum;

    pub const MAX_TRANSPORT_TYPES: i32 = 1000;

    #[hal_enum(i32)]
    #[derive(Default)]
    pub enum TransportType {
        Default = 0,
        UartH4 = 1,
        VendorStart = 100,
        VendorEnd = 199, // Reserve types from 100 to 199 for vendors.
        #[default]
        Unknown = 1000,
    }
}

pub mod power {
    use crate::hal_enum;

    /// Enumerates the sources that can trigger a "wake-up" event in the system.
    ///
    /// This enum defines the different components or processes that might need to
    /// signal a wake-up condition. Each enumerator represents a specific source
    /// and provides context for why a wake-up might be necessary.
    ///
    /// ╔═══════════════╦═══════════════╦═══════════════════════════════════════╗
    /// ║ WakeSource    ║ Used By       ║ Description                           ║
    /// ╠═══════════════╬═══════════════╬═══════════════════════════════════════╣
    /// ║ kTx           ║ TX thread     ║ Used in all TX tasks, released after  ║
    /// ║               ║               ║ the packet is written to transport.   ║
    /// ╠═══════════════╬═══════════════╬═══════════════════════════════════════╣
    /// ║ kRx           ║ RX thread     ║ Used in all RX tasks, released when   ║
    /// ║               ║               ║ the packet is dispatched to the       ║
    /// ║               ║               ║ client.                               ║
    /// ╠═══════════════╬═══════════════╬═══════════════════════════════════════╣
    /// ║ kHciBusy      ║ TX thread     ║ Used to cover HCI command and event   ║
    /// ║               ║               ║ flow control.                         ║
    /// ╠═══════════════╬═══════════════╬═══════════════════════════════════════╣
    /// ║ kRouterTask   ║ Binder thread ║ Acquired by the binder thread after   ║
    /// ║               ║ TX thread     ║ posting a task to the TX worker.      ║
    /// ║               ║               ║ Released by the TX thread after       ║
    /// ║               ║               ║ completing the task.                  ║
    /// ╠═══════════════╬═══════════════╬═══════════════════════════════════════╣
    /// ║ kTransport    ║ Optional      ║ Used by the transport layer. The use  ║
    /// ║               ║               ║ case can vary based on its            ║
    /// ║               ║               ║ requirement.                          ║
    /// ╠═══════════════╬═══════════════╬═══════════════════════════════════════╣
    /// ║ kInitialize   ║ Binder thread ║ Used during the initialization of the ║
    /// ║               ║               ║ HAL.                                  ║
    /// ╠═══════════════╬═══════════════╬═══════════════════════════════════════╣
    /// ║ kClose        ║ Binder thread ║ Used during the closing of the HAL.   ║
    /// ╚═══════════════╩═══════════════╩═══════════════════════════════════════╝
    #[hal_enum(u8)]
    pub enum WakeSource {
        Tx = 0,
        Rx = 1,
        HciBusy = 2,
        RouterTask = 3,
        Transport = 4,
        Initialize = 5,
        Close = 6,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[hal_enum(u8)]
    #[derive(Default)]
    enum TestEnum {
        #[default]
        A = 0,
        B = 1,
    }

    #[test]
    fn test_hal_enum_macro_output() {
        // Test Display
        assert_eq!(format!("{:?}", TestEnum::A), "A");
        assert_eq!(format!("{:?}", TestEnum::B), "B");

        // Test From<Enum> for repr
        assert_eq!(u8::from(TestEnum::A), 0);
        assert_eq!(u8::from(TestEnum::B), 1);

        // Test TryFromPrimitive (from num_enum)
        assert_eq!(TestEnum::try_from(0), Ok(TestEnum::A));
        assert_eq!(TestEnum::try_from(1), Ok(TestEnum::B));
        assert!(TestEnum::try_from(2).is_err());

        // Test Default (ensures macro passes through other attributes)
        assert_eq!(TestEnum::default(), TestEnum::A);
    }

    #[test]
    fn test_hci_packet_type_try_from() {
        use core::convert::TryFrom;
        assert_eq!(HciPacketType::try_from(0x01), Ok(HciPacketType::Command));
        assert_eq!(HciPacketType::try_from(0x04), Ok(HciPacketType::Event));
        assert!(HciPacketType::try_from(0xff).is_err());
    }

    #[test]
    fn test_hci_constants_get_preamble_size() {
        assert_eq!(
            HciConstants::get_preamble_size(HciPacketType::Command),
            HciConstants::HCI_COMMAND_PREAMBLE_SIZE
        );
        assert_eq!(
            HciConstants::get_preamble_size(HciPacketType::Event),
            HciConstants::HCI_EVENT_PREAMBLE_SIZE
        );
    }

    #[test]
    fn test_hci_constants_get_packet_length_offset() {
        assert_eq!(
            HciConstants::get_packet_length_offset(HciPacketType::Command),
            HciConstants::HCI_COMMAND_LENGTH_OFFSET
        );
        assert_eq!(
            HciConstants::get_packet_length_offset(HciPacketType::Event),
            HciConstants::HCI_EVENT_LENGTH_OFFSET
        );
    }
}
