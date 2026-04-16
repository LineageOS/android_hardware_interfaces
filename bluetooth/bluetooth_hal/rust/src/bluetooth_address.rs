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

use std::fmt;

pub const BLUETOOTH_ADDRESS_LENGTH: usize = 6;

#[derive(Clone, Copy, PartialEq, Eq)]
pub struct BluetoothAddress {
    val: u64,
}

impl BluetoothAddress {
    pub const fn from_be_bytes(bytes: [u8; BLUETOOTH_ADDRESS_LENGTH]) -> Self {
        let val = ((bytes[0] as u64) << 40)
            | ((bytes[1] as u64) << 32)
            | ((bytes[2] as u64) << 24)
            | ((bytes[3] as u64) << 16)
            | ((bytes[4] as u64) << 8)
            | (bytes[5] as u64);
        Self { val }
    }

    pub const fn from_le_bytes(bytes: [u8; BLUETOOTH_ADDRESS_LENGTH]) -> Self {
        let val = ((bytes[5] as u64) << 40)
            | ((bytes[4] as u64) << 32)
            | ((bytes[3] as u64) << 24)
            | ((bytes[2] as u64) << 16)
            | ((bytes[1] as u64) << 8)
            | (bytes[0] as u64);
        Self { val }
    }

    pub const fn to_be_bytes(&self) -> [u8; BLUETOOTH_ADDRESS_LENGTH] {
        [
            (self.val >> 40) as u8,
            (self.val >> 32) as u8,
            (self.val >> 24) as u8,
            (self.val >> 16) as u8,
            (self.val >> 8) as u8,
            self.val as u8,
        ]
    }

    pub const fn to_le_bytes(&self) -> [u8; BLUETOOTH_ADDRESS_LENGTH] {
        [
            self.val as u8,
            (self.val >> 8) as u8,
            (self.val >> 16) as u8,
            (self.val >> 24) as u8,
            (self.val >> 32) as u8,
            (self.val >> 40) as u8,
        ]
    }

    pub fn to_full_string(&self) -> String {
        format!("{:?}", self)
    }
}

impl fmt::Debug for BluetoothAddress {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let bytes = self.to_be_bytes();
        write!(
            f,
            "{:02X}:{:02X}:{:02X}:{:02X}:{:02X}:{:02X}",
            bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5]
        )
    }
}

impl fmt::Display for BluetoothAddress {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let bytes = self.to_be_bytes();
        write!(f, "XX:XX:XX:XX:{:02X}:{:02X}", bytes[4], bytes[5])
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_bluetooth_address_be_conversion() {
        let original_bytes = [0x11, 0x22, 0x33, 0x44, 0x55, 0x66];
        let addr = BluetoothAddress::from_be_bytes(original_bytes);
        assert_eq!(addr.to_be_bytes(), original_bytes);
        // Numerically: 0x112233445566
        assert_eq!(addr.val, 0x112233445566);
    }

    #[test]
    fn test_bluetooth_address_le_conversion() {
        let original_bytes = [0x66, 0x55, 0x44, 0x33, 0x22, 0x11];
        let addr = BluetoothAddress::from_le_bytes(original_bytes);
        assert_eq!(addr.to_le_bytes(), original_bytes);
        // Numerically: 0x112233445566 (since 0x66 is the first byte in LE)
        assert_eq!(addr.val, 0x112233445566);
    }

    #[test]
    fn test_bluetooth_address_to_string() {
        let addr = BluetoothAddress::from_be_bytes([0x11, 0x22, 0x33, 0x44, 0x55, 0x66]);
        assert_eq!(format!("{}", addr), "XX:XX:XX:XX:55:66");
        assert_eq!(addr.to_full_string(), "11:22:33:44:55:66");
    }

    #[test]
    fn test_bluetooth_address_with_alphanumeric() {
        let addr = BluetoothAddress::from_be_bytes([0x1a, 0xb2, 0x3c, 0xd4, 0xe5, 0x6f]);
        assert_eq!(format!("{}", addr), "XX:XX:XX:XX:E5:6F");
        assert_eq!(addr.to_full_string(), "1A:B2:3C:D4:E5:6F");
    }

    #[test]
    fn test_bluetooth_address_new_default() {
        let addr = BluetoothAddress::from_be_bytes([0u8; 6]);
        assert_eq!(format!("{}", addr), "XX:XX:XX:XX:00:00");
        assert_eq!(addr.to_full_string(), "00:00:00:00:00:00");
    }
}
