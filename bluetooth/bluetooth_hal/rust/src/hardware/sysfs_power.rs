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

//! Sysfs-based Power Control Implementation.

use std::fs::{File, OpenOptions};
use std::io::Write;
use std::os::fd::OwnedFd;
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::thread;
use std::time::Duration;

use crate::hardware::{ControlError, PowerControl, Result};

pub struct SysfsPowerControl {
    rfkill_state_path: Option<PathBuf>,
    lpm_waking_node: PathBuf,
    lpm_enable_node: PathBuf,
    lpm_wakelock_node: PathBuf,
    lpm_fd: Mutex<Option<OwnedFd>>,
}

impl SysfsPowerControl {
    pub fn new(
        rfkill_state_path: Option<PathBuf>,
        lpm_waking_node: PathBuf,
        lpm_enable_node: PathBuf,
        lpm_wakelock_node: PathBuf,
    ) -> Self {
        Self {
            rfkill_state_path,
            lpm_waking_node,
            lpm_enable_node,
            lpm_wakelock_node,
            lpm_fd: Mutex::new(None),
        }
    }

    // Helper function to write a single character to a path.
    fn write_char_to_path(&self, path: &Path, value: char) -> Result<()> {
        let mut file = OpenOptions::new().write(true).open(path).map_err(ControlError::IoError)?;

        let buf = [value as u8];
        file.write_all(&buf).map_err(ControlError::IoError)?;
        Ok(())
    }
}

impl PowerControl for SysfsPowerControl {
    fn set_power(&self, is_enabled: bool) -> Result<()> {
        let Some(ref path) = self.rfkill_state_path else {
            log::info!("Power sequence is not controlled by Bluetooth HAL (rfkill path is None).");
            return Ok(());
        };

        let value = if is_enabled { '1' } else { '0' };
        self.write_char_to_path(path, value)?;
        log::info!("Successfully set rfkill power to: {}", value);
        Ok(())
    }

    fn setup_low_power_mode(&self) -> Result<()> {
        log::info!("LPM enabling");

        // 1. Open lpm_waking_node and store the FD in lpm_fd.
        let waking_file = OpenOptions::new()
            .write(true)
            .open(&self.lpm_waking_node)
            .map_err(ControlError::IoError)?;

        let waking_fd = OwnedFd::from(waking_file);

        // 2. Open lpm_enable_node and write '1' to enable LPM driver.
        self.write_char_to_path(&self.lpm_enable_node, '1')?;

        // 3. Write '1' to waking_fd to wake up LPM (Safe using cloned FD).
        let dup_fd = waking_fd.try_clone().map_err(ControlError::IoError)?;
        let mut raw_file = File::from(dup_fd);
        raw_file.write_all(b"1").map_err(ControlError::IoError)?;

        // Save to Mutex.
        let mut guard = self.lpm_fd.lock().unwrap_or_else(|err| err.into_inner());
        *guard = Some(waking_fd);

        Ok(())
    }

    fn teardown_low_power_mode(&self) -> Result<()> {
        log::info!("LPM disabling.");

        // 1. Close lpm_fd (automatic drop when setting to None).
        {
            let mut guard = self.lpm_fd.lock().unwrap_or_else(|err| err.into_inner());
            *guard = None;
        }

        // 2. Write '0' to disable LPM driver.
        self.write_char_to_path(&self.lpm_enable_node, '0')?;
        Ok(())
    }

    fn resume_from_low_power_mode(&self) -> Result<()> {
        let guard = self.lpm_fd.lock().unwrap_or_else(|err| err.into_inner());
        let Some(ref fd) = *guard else {
            // LPM is not enabled.
            return Ok(());
        };

        // Safe write using cloned FD.
        let dup_fd = fd.try_clone().map_err(ControlError::IoError)?;
        let mut raw_file = File::from(dup_fd);
        raw_file.write_all(b"1").map_err(ControlError::IoError)?;

        // TODO(b/516392871): check current state instead of blindly sleep
        // Wait for hardware to stabilize (10ms).
        thread::sleep(Duration::from_millis(10));
        log::debug!("LPM Resume: Assert");
        Ok(())
    }

    fn suspend_to_low_power_mode(&self) -> Result<()> {
        let guard = self.lpm_fd.lock().unwrap_or_else(|err| err.into_inner());
        let Some(ref fd) = *guard else {
            // LPM is not enabled.
            return Ok(());
        };

        // Safe write using cloned FD.
        let dup_fd = fd.try_clone().map_err(ControlError::IoError)?;
        let mut raw_file = File::from(dup_fd);
        raw_file.write_all(b"0").map_err(ControlError::IoError)?;

        log::debug!("LPM Suspend: Deassert");
        Ok(())
    }

    fn is_low_power_mode_setup_completed(&self) -> bool {
        self.lpm_fd.lock().unwrap_or_else(|err| err.into_inner()).is_some()
    }

    fn config_receiver_wakelock_time(&self, duration: Duration) -> Result<()> {
        let millis = duration.as_millis() as i32;
        if millis == 0 {
            return Ok(());
        }
        if millis < 0 {
            return Err(ControlError::HardwareError(format!("Invalid duration: {:?}", duration)));
        }

        log::info!("Config receiver wakelock time: {} ms", millis);

        let mut file = OpenOptions::new()
            .write(true)
            .open(&self.lpm_wakelock_node)
            .map_err(ControlError::IoError)?;

        let val_str = millis.to_string();
        file.write_all(val_str.as_bytes()).map_err(ControlError::IoError)?;
        Ok(())
    }
}
