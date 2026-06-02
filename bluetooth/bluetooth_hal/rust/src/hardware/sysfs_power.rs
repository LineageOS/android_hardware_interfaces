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

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::{env, error, fs, io, process, result};

    type TestResult = result::Result<(), Box<dyn error::Error>>;

    // Counter to ensure unique temp file names.
    static TEMP_FILE_COUNTER: AtomicU64 = AtomicU64::new(0);

    // Creates a unique temporary file in the system temp directory and returns its path.
    // The file is pre-created because SysfsPowerControl expects nodes to already exist.
    fn create_temp_file(prefix: &str) -> io::Result<PathBuf> {
        let mut path = env::temp_dir();
        let unique_id = TEMP_FILE_COUNTER.fetch_add(1, Ordering::Relaxed);
        let process_id = process::id();
        let thread_id = thread::current().id();
        path.push(format!("bt_hal_test_{}_{:?}_{}_{}", process_id, thread_id, unique_id, prefix));
        File::create(&path)?;
        Ok(path)
    }

    // Test fixture managing temporary files for SysfsPowerControl.
    // The files are automatically cleaned up on drop.
    struct TestFixture {
        rfkill_path: Option<PathBuf>,
        lpm_waking_path: PathBuf,
        lpm_enable_path: PathBuf,
        lpm_wakelock_path: PathBuf,
        temp_files: Vec<PathBuf>,
    }

    impl TestFixture {
        // Creates a new TestFixture. If `has_rfkill` is true, creates an rfkill node.
        fn new(has_rfkill: bool) -> io::Result<Self> {
            let mut temp_files = Vec::new();
            let rfkill_path = if has_rfkill {
                let path = create_temp_file("rfkill")?;
                temp_files.push(path.clone());
                Some(path)
            } else {
                None
            };
            let lpm_waking_path = create_temp_file("lpm_waking")?;
            temp_files.push(lpm_waking_path.clone());
            let lpm_enable_path = create_temp_file("lpm_enable")?;
            temp_files.push(lpm_enable_path.clone());
            let lpm_wakelock_path = create_temp_file("lpm_wakelock")?;
            temp_files.push(lpm_wakelock_path.clone());

            Ok(Self {
                rfkill_path,
                lpm_waking_path,
                lpm_enable_path,
                lpm_wakelock_path,
                temp_files,
            })
        }

        // Instantiates a new SysfsPowerControl with the managed paths.
        fn power_control(&self) -> SysfsPowerControl {
            SysfsPowerControl::new(
                self.rfkill_path.clone(),
                self.lpm_waking_path.clone(),
                self.lpm_enable_path.clone(),
                self.lpm_wakelock_path.clone(),
            )
        }
    }

    impl Drop for TestFixture {
        fn drop(&mut self) {
            for path in &self.temp_files {
                let _ = fs::remove_file(path);
            }
        }
    }

    // --- set_power Tests ---

    #[googletest::test]
    fn test_set_power_enabled_writes_one() -> TestResult {
        // Given: A SysfsPowerControl with a valid rfkill path.
        let fixture = TestFixture::new(true)?;
        let control = fixture.power_control();

        // When: set_power is called with true.
        let result = control.set_power(true);

        // Then: The operation succeeds, and '1' is written to the rfkill file.
        expect_that!(result, ok(anything()));
        let rfkill_path = fixture.rfkill_path.as_ref().ok_or("rfkill_path is None")?;
        let content = fs::read_to_string(rfkill_path)?;
        expect_that!(content, eq("1"));
        Ok(())
    }

    #[googletest::test]
    fn test_set_power_disabled_writes_zero() -> TestResult {
        // Given: A SysfsPowerControl with a valid rfkill path.
        let fixture = TestFixture::new(true)?;
        let control = fixture.power_control();

        // When: set_power is called with false.
        let result = control.set_power(false);

        // Then: The operation succeeds, and '0' is written to the rfkill file.
        expect_that!(result, ok(anything()));
        let rfkill_path = fixture.rfkill_path.as_ref().ok_or("rfkill_path is None")?;
        let content = fs::read_to_string(rfkill_path)?;
        expect_that!(content, eq("0"));
        Ok(())
    }

    #[googletest::test]
    fn test_set_power_with_none_path_does_nothing() -> TestResult {
        // Given: A SysfsPowerControl where the rfkill path is None.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();

        // When: set_power is called.
        let result = control.set_power(true);

        // Then: The operation succeeds, doing nothing.
        expect_that!(result, ok(anything()));
        Ok(())
    }

    #[googletest::test]
    fn test_set_power_write_error() -> TestResult {
        // Given: A SysfsPowerControl, but the rfkill file has been removed.
        let fixture = TestFixture::new(true)?;
        let control = fixture.power_control();
        let rfkill_file_path = fixture.rfkill_path.as_ref().ok_or("rfkill_path is None")?;
        fs::remove_file(rfkill_file_path)?;

        // When: set_power is called.
        let result = control.set_power(true);

        // Then: The operation fails with an IoError.
        expect_that!(result, err(anything()));
        Ok(())
    }

    // --- setup_low_power_mode Tests ---

    #[googletest::test]
    fn test_setup_low_power_mode_success() -> TestResult {
        // Given: A SysfsPowerControl with valid nodes.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();

        // When: setup_low_power_mode is called.
        let result = control.setup_low_power_mode();

        // Then:
        // 1. The operation succeeds.
        // 2. The lpm_enable node contains '1'.
        // 3. The lpm_waking node contains '1'.
        // 4. LPM setup is completed.
        expect_that!(result, ok(anything()));

        let enable_content = fs::read_to_string(&fixture.lpm_enable_path)?;
        expect_that!(enable_content, eq("1"));

        let waking_content = fs::read_to_string(&fixture.lpm_waking_path)?;
        expect_that!(waking_content, eq("1"));

        expect_that!(control.is_low_power_mode_setup_completed(), eq(true));
        Ok(())
    }

    #[googletest::test]
    fn test_setup_low_power_mode_waking_node_error() -> TestResult {
        // Given: A SysfsPowerControl, but the lpm_waking file is missing.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();
        fs::remove_file(&fixture.lpm_waking_path)?;

        // When: setup_low_power_mode is called.
        let result = control.setup_low_power_mode();

        // Then: The operation fails and LPM setup is not completed.
        expect_that!(result, err(anything()));
        expect_that!(control.is_low_power_mode_setup_completed(), eq(false));
        Ok(())
    }

    #[googletest::test]
    fn test_setup_low_power_mode_enable_node_error() -> TestResult {
        // Given: A SysfsPowerControl, but the lpm_enable file is missing.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();
        fs::remove_file(&fixture.lpm_enable_path)?;

        // When: setup_low_power_mode is called.
        let result = control.setup_low_power_mode();

        // Then: The operation fails and LPM setup is not completed.
        expect_that!(result, err(anything()));
        expect_that!(control.is_low_power_mode_setup_completed(), eq(false));
        Ok(())
    }

    // --- teardown_low_power_mode Tests ---

    #[googletest::test]
    fn test_teardown_low_power_mode_success() -> TestResult {
        // Given: A SysfsPowerControl that has successfully setup LPM.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();
        control.setup_low_power_mode()?;

        // When: teardown_low_power_mode is called.
        let result = control.teardown_low_power_mode();

        // Then:
        // 1. The operation succeeds.
        // 2. The lpm_enable node contains '0'.
        // 3. LPM setup is no longer marked as completed.
        expect_that!(result, ok(anything()));

        let enable_content = fs::read_to_string(&fixture.lpm_enable_path)?;
        expect_that!(enable_content, eq("0"));

        expect_that!(control.is_low_power_mode_setup_completed(), eq(false));
        Ok(())
    }

    #[googletest::test]
    fn test_teardown_low_power_mode_enable_node_error() -> TestResult {
        // Given: A SysfsPowerControl with active LPM setup, but lpm_enable file is removed.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();
        control.setup_low_power_mode()?;
        fs::remove_file(&fixture.lpm_enable_path)?;

        // When: teardown_low_power_mode is called.
        let result = control.teardown_low_power_mode();

        // Then: The operation fails, but the internal setup completed flag is still cleared.
        expect_that!(result, err(anything()));
        expect_that!(control.is_low_power_mode_setup_completed(), eq(false));
        Ok(())
    }

    // --- resume_from_low_power_mode Tests ---

    #[googletest::test]
    fn test_resume_from_low_power_mode_when_not_setup() -> TestResult {
        // Given: A SysfsPowerControl that has NOT setup LPM.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();

        // When: resume_from_low_power_mode is called.
        let result = control.resume_from_low_power_mode();

        // Then: The operation succeeds and does nothing.
        expect_that!(result, ok(anything()));
        Ok(())
    }

    #[googletest::test]
    fn test_resume_from_low_power_mode_success() -> TestResult {
        // Given: A SysfsPowerControl with active LPM setup.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();
        control.setup_low_power_mode()?;

        // When: resume_from_low_power_mode is called.
        let result = control.resume_from_low_power_mode();

        // Then:
        // 1. The operation succeeds.
        // 2. The waking node contains "11" (initial '1' from setup + '1' from resume).
        expect_that!(result, ok(anything()));

        let waking_content = fs::read_to_string(&fixture.lpm_waking_path)?;
        expect_that!(waking_content, eq("11"));
        Ok(())
    }

    // --- suspend_to_low_power_mode Tests ---

    #[googletest::test]
    fn test_suspend_to_low_power_mode_when_not_setup() -> TestResult {
        // Given: A SysfsPowerControl that has NOT setup LPM.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();

        // When: suspend_to_low_power_mode is called.
        let result = control.suspend_to_low_power_mode();

        // Then: The operation succeeds and does nothing.
        expect_that!(result, ok(anything()));
        Ok(())
    }

    #[googletest::test]
    fn test_suspend_to_low_power_mode_success() -> TestResult {
        // Given: A SysfsPowerControl with active LPM setup.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();
        control.setup_low_power_mode()?;

        // When: suspend_to_low_power_mode is called.
        let result = control.suspend_to_low_power_mode();

        // Then:
        // 1. The operation succeeds.
        // 2. The waking node contains "10" (initial '1' from setup + '0' from suspend).
        expect_that!(result, ok(anything()));

        let waking_content = fs::read_to_string(&fixture.lpm_waking_path)?;
        expect_that!(waking_content, eq("10"));
        Ok(())
    }

    // --- config_receiver_wakelock_time Tests ---

    #[googletest::test]
    fn test_config_receiver_wakelock_time_zero_duration_does_nothing() -> TestResult {
        // Given: A SysfsPowerControl.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();

        // When: config_receiver_wakelock_time is called with Duration::ZERO.
        let result = control.config_receiver_wakelock_time(Duration::ZERO);

        // Then: The operation succeeds, and lpm_wakelock file remains empty (or original state).
        expect_that!(result, ok(anything()));
        let content = fs::read_to_string(&fixture.lpm_wakelock_path)?;
        expect_that!(content, eq(""));
        Ok(())
    }

    #[googletest::test]
    fn test_config_receiver_wakelock_time_positive_duration_writes_millis() -> TestResult {
        // Given: A SysfsPowerControl.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();

        // When: config_receiver_wakelock_time is called with a valid duration (150ms).
        let result = control.config_receiver_wakelock_time(Duration::from_millis(150));

        // Then: The operation succeeds, and "150" is written to the lpm_wakelock file.
        expect_that!(result, ok(anything()));
        let content = fs::read_to_string(&fixture.lpm_wakelock_path)?;
        expect_that!(content, eq("150"));
        Ok(())
    }

    #[googletest::test]
    fn test_config_receiver_wakelock_time_overflow_duration_returns_hardware_error() -> TestResult {
        // Given: A SysfsPowerControl.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();

        // Use a massive duration that triggers overflow when converted to i32 millis.
        // i32::MAX is 2147483647.
        // i32::MAX + 1 as milliseconds converts to negative in i32.
        let duration = Duration::from_millis(i32::MAX as u64 + 1);

        // When: config_receiver_wakelock_time is called.
        let result = control.config_receiver_wakelock_time(duration);

        // Then: The operation fails with a HardwareError indicating invalid duration.
        expect_that!(result, err(anything()));
        Ok(())
    }

    #[googletest::test]
    fn test_config_receiver_wakelock_time_write_error() -> TestResult {
        // Given: A SysfsPowerControl, but the lpm_wakelock file is missing.
        let fixture = TestFixture::new(false)?;
        let control = fixture.power_control();
        fs::remove_file(&fixture.lpm_wakelock_path)?;

        // When: config_receiver_wakelock_time is called.
        let result = control.config_receiver_wakelock_time(Duration::from_millis(150));

        // Then: The operation fails.
        expect_that!(result, err(anything()));
        Ok(())
    }
}
