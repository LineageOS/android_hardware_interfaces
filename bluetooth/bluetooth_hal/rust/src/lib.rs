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

//! Bluetooth HAL Rust Implementation

pub mod bluetooth_address;
pub mod chip;
pub mod hardware;
pub mod packet;
pub mod router;
pub mod transport;
pub mod types;
pub(crate) mod util;

pub use bluetooth_address::BluetoothAddress;
pub use bluetooth_hal_macros::hal_enum;
pub use packet::Packet;
