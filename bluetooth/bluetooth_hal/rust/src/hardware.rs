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

//! Bluetooth HAL Device Hardware Control Module.

pub mod sysfs_power;
pub mod termios_uart;

use crate::types::BaudRate;

use std::os::fd::{BorrowedFd, OwnedFd};
use std::time::Duration;
use std::{io, result};
use thiserror::Error;

#[derive(Error, Debug)]
pub enum ControlError {
    #[error("Hardware Failure: {0}")]
    HardwareError(String),
    #[error("Timed out during operation")]
    Timeout,
    #[error("POSIX Interface Error: {0}")]
    IoError(#[from] io::Error),
}

pub type Result<T> = result::Result<T, ControlError>;

#[cfg_attr(test, mockall::automock)]
pub trait PowerControl: Send + Sync {
    fn set_power(&self, is_enabled: bool) -> Result<()>;
    fn setup_low_power_mode(&self) -> Result<()>;
    fn teardown_low_power_mode(&self) -> Result<()>;
    fn resume_from_low_power_mode(&self) -> Result<()>;
    fn suspend_to_low_power_mode(&self) -> Result<()>;
    fn is_low_power_mode_setup_completed(&self) -> bool;
    fn config_receiver_wakelock_time(&self, duration: Duration) -> Result<()>;
}

#[cfg_attr(test, mockall::automock)]
pub trait LinkControl: Send + Sync {
    fn open(&self) -> Result<OwnedFd>;
    fn close(&self) -> Result<()>;
    fn set_skip_suspend(&self, skip_suspend: bool) -> Result<()>;
}

pub trait UartControl: LinkControl {
    fn update_baud_rate<'a>(&self, fd: BorrowedFd<'a>, baud_rate: BaudRate) -> Result<()>;
}

#[cfg(test)]
mockall::mock! {
    pub UartControl {}
    impl LinkControl for UartControl {
        fn open(&self) -> Result<OwnedFd>;
        fn close(&self) -> Result<()>;
        fn set_skip_suspend(&self, skip_suspend: bool) -> Result<()>;
    }
    impl UartControl for UartControl {
        fn update_baud_rate<'a>(&self, fd: BorrowedFd<'a>, baud_rate: BaudRate) -> Result<()>;
    }
}
