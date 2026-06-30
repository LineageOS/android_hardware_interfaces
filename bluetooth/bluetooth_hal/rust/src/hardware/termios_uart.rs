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

//! Termios-based UART Port Control Implementation.

use nix::libc;
use nix::sys::termios::{self, BaudRate as NixBaudRate, ControlFlags, FlushArg, SetArg};
use std::fs::OpenOptions;
use std::io::Write;
use std::os::fd::{AsFd, BorrowedFd, OwnedFd};
use std::os::unix::fs::OpenOptionsExt;
use std::path::PathBuf;
use std::thread;
use std::time::Duration;

use crate::hardware::{ControlError, LinkControl, Result, UartControl};
use crate::types::BaudRate;

pub struct TermiosUartControl {
    port_path: PathBuf,
    uart_ctrl_node: PathBuf,
}

impl TermiosUartControl {
    pub fn new(port_path: PathBuf, uart_ctrl_node: PathBuf) -> Self {
        Self { port_path, uart_ctrl_node }
    }

    // Helper to configure UART Termios parameters (Raw mode, CRTSCTS, B115200).
    fn configure_uart(&self, fd: BorrowedFd<'_>) -> Result<()> {
        let mut tty_attrs =
            termios::tcgetattr(fd).map_err(|err| ControlError::IoError(err.into()))?;

        termios::cfmakeraw(&mut tty_attrs);
        // Enable hardware flow control (RTS/CTS).
        tty_attrs.control_flags.insert(ControlFlags::CRTSCTS);

        // Default speed to 115200.
        termios::cfsetspeed(&mut tty_attrs, NixBaudRate::B115200)
            .map_err(|err| ControlError::IoError(err.into()))?;

        termios::tcsetattr(fd, SetArg::TCSANOW, &tty_attrs)
            .map_err(|err| ControlError::IoError(err.into()))?;

        termios::tcflush(fd, FlushArg::TCIOFLUSH)
            .map_err(|err| ControlError::IoError(err.into()))?;

        Ok(())
    }

    fn to_nix_baud_rate(&self, baud_rate: BaudRate) -> Result<NixBaudRate> {
        match baud_rate {
            BaudRate::Rate115200 => Ok(NixBaudRate::B115200),
            BaudRate::Rate3000000 => Ok(NixBaudRate::B3000000),
            BaudRate::Rate4000000 => Ok(NixBaudRate::B4000000),
            _ => {
                Err(ControlError::HardwareError(format!("Unsupported baud rate: {:?}", baud_rate)))
            }
        }
    }
}

impl LinkControl for TermiosUartControl {
    fn open(&self) -> Result<OwnedFd> {
        log::info!("Opening UART port: {:?}", self.port_path);

        let mut options = OpenOptions::new();
        options.read(true).write(true);

        // Set O_NOCTTY (don't become control terminal) and O_NONBLOCK (non-blocking I/O).
        options.custom_flags(libc::O_NOCTTY | libc::O_NONBLOCK);

        let file = options.open(&self.port_path).map_err(ControlError::IoError)?;
        let fd = OwnedFd::from(file);

        // Configure Termios parameters.
        self.configure_uart(fd.as_fd())?;

        // Wait for hardware to stabilize (50ms).
        thread::sleep(Duration::from_millis(50));

        Ok(fd)
    }

    fn close(&self) -> Result<()> {
        // RAII handles closing the FD.
        log::info!("TermiosUartControl::close called (RAII will handle actual fd close).");
        Ok(())
    }

    fn set_skip_suspend(&self, skip_suspend: bool) -> Result<()> {
        log::info!("Setting UART skip suspend to: {}", skip_suspend);

        let mut file = OpenOptions::new()
            .write(true)
            .open(&self.uart_ctrl_node)
            .map_err(ControlError::IoError)?;

        const UART_SKIP_SUSPEND_ENABLE: &[u8] = b"8";
        const UART_SKIP_SUSPEND_DISABLE: &[u8] = b"9";

        let command =
            if skip_suspend { UART_SKIP_SUSPEND_ENABLE } else { UART_SKIP_SUSPEND_DISABLE };
        file.write_all(command).map_err(ControlError::IoError)?;
        Ok(())
    }
}

impl UartControl for TermiosUartControl {
    fn update_baud_rate<'a>(&self, fd: BorrowedFd<'a>, baud_rate: BaudRate) -> Result<()> {
        let nix_rate = self.to_nix_baud_rate(baud_rate)?;
        log::info!("Updating UART baud rate to: {:?}", baud_rate);

        let mut tty_attrs =
            termios::tcgetattr(fd).map_err(|err| ControlError::IoError(err.into()))?;

        termios::cfsetspeed(&mut tty_attrs, nix_rate)
            .map_err(|err| ControlError::IoError(err.into()))?;

        termios::tcsetattr(fd, SetArg::TCSANOW, &tty_attrs)
            .map_err(|err| ControlError::IoError(err.into()))?;

        termios::tcflush(fd, FlushArg::TCIOFLUSH)
            .map_err(|err| ControlError::IoError(err.into()))?;

        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use googletest::prelude::*;
    use nix::fcntl::OFlag;
    use nix::pty;
    use std::fs::{self, File, OpenOptions};
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::{env, error, io, process, result};

    type TestResult = result::Result<(), Box<dyn error::Error>>;

    // Counter to ensure unique temp file names.
    static TEMP_FILE_COUNTER: AtomicU64 = AtomicU64::new(0);

    // Helper to create a unique temp file for nodes like uart_ctrl_node.
    fn create_temp_file(prefix: &str) -> io::Result<PathBuf> {
        let mut path = env::temp_dir();
        let unique_id = TEMP_FILE_COUNTER.fetch_add(1, Ordering::Relaxed);
        let process_id = process::id();
        let thread_id = thread::current().id();
        path.push(format!("bt_uart_test_{}_{:?}_{}_{}", process_id, thread_id, unique_id, prefix));
        File::create(&path)?;
        Ok(path)
    }

    // Test fixture managing resources for TermiosUartControl tests.
    #[allow(dead_code)]
    struct TestFixture {
        pty_master: Option<OwnedFd>,
        pty_slave: Option<OwnedFd>,
        port_path: PathBuf,
        uart_ctrl_node: PathBuf,
        temp_files: Vec<PathBuf>,
    }

    impl TestFixture {
        // Creates a new TestFixture. If `use_pty` is true, allocates a PTY pair
        // and uses the slave's procfs fd path as port_path. Otherwise, uses a regular file.
        fn new(use_pty: bool) -> result::Result<Self, Box<dyn error::Error>> {
            let mut temp_files = Vec::new();
            let uart_ctrl_node = create_temp_file("uart_ctrl")?;
            temp_files.push(uart_ctrl_node.clone());

            if use_pty {
                // Allocate a master PTY using standard POSIX.1 APIs to avoid linking libutil.
                let master_fd = pty::posix_openpt(OFlag::O_RDWR | OFlag::O_NOCTTY)?;
                pty::grantpt(&master_fd)?;
                pty::unlockpt(&master_fd)?;

                // SAFETY: pty::ptsname is thread-unsafe in raw libc, but we call it synchronously in
                // our unit test setup before spawning any concurrent threads.
                let slave_name = unsafe { pty::ptsname(&master_fd) }?;
                let port_path = PathBuf::from(slave_name);

                // Open slave FD so we keep it open for the duration of the test.
                let slave_file = OpenOptions::new().read(true).write(true).open(&port_path)?;
                let pty_slave = OwnedFd::from(slave_file);

                Ok(Self {
                    pty_master: Some(master_fd.into()),
                    pty_slave: Some(pty_slave),
                    port_path,
                    uart_ctrl_node,
                    temp_files,
                })
            } else {
                // Use a regular file which will fail termios operations (not a TTY).
                let port_path = create_temp_file("regular_port")?;
                temp_files.push(port_path.clone());

                Ok(Self {
                    pty_master: None,
                    pty_slave: None,
                    port_path,
                    uart_ctrl_node,
                    temp_files,
                })
            }
        }

        // Instantiates TermiosUartControl.
        fn uart_control(&self) -> TermiosUartControl {
            TermiosUartControl::new(self.port_path.clone(), self.uart_ctrl_node.clone())
        }
    }

    impl Drop for TestFixture {
        fn drop(&mut self) {
            for path in &self.temp_files {
                let _ = fs::remove_file(path);
            }
        }
    }

    // --- open & close Tests ---

    #[googletest::test]
    fn test_open_success_configures_raw_mode_and_flow_control() -> TestResult {
        // Given: A TermiosUartControl initialized with a valid PTY slave device node.
        let fixture = TestFixture::new(true)?;
        let control = fixture.uart_control();

        // When: open is called.
        let result = control.open();

        // Then:
        // 1. The port is successfully opened and a valid OwnedFd is returned.
        // 2. The port attributes are verified to be in raw mode with CRTSCTS flow control enabled.
        // 3. Default speed is B115200.
        expect_that!(result, ok(anything()));
        let file_descriptor = result?;

        let tty_attrs = termios::tcgetattr(file_descriptor.as_fd())?;
        expect_that!(tty_attrs.control_flags.contains(ControlFlags::CRTSCTS), eq(true));

        let speed = termios::cfgetospeed(&tty_attrs);
        expect_that!(speed, eq(NixBaudRate::B115200));
        Ok(())
    }

    #[googletest::test]
    fn test_open_non_existent_port_fails_with_io_error() -> TestResult {
        // Given: A TermiosUartControl with a non-existent path.
        let fixture = TestFixture::new(false)?;
        let control = TermiosUartControl::new(
            PathBuf::from("/dev/non_existent_uart_port_abc"),
            fixture.uart_ctrl_node.clone(),
        );

        // When: open is called.
        let result = control.open();

        // Then: The operation fails with an IoError.
        expect_that!(result, err(anything()));
        Ok(())
    }

    #[googletest::test]
    fn test_open_regular_file_fails_with_not_tty_error() -> TestResult {
        // Given: A TermiosUartControl with a regular file (non-TTY) as the port path.
        let fixture = TestFixture::new(false)?;
        let control = fixture.uart_control();

        // When: open is called.
        let result = control.open();

        // Then: The operation fails because standard termios config (tcgetattr) fails on non-TTY.
        expect_that!(result, err(anything()));
        Ok(())
    }

    #[googletest::test]
    fn test_close_always_succeeds() -> TestResult {
        // Given: A TermiosUartControl.
        let fixture = TestFixture::new(false)?;
        let control = fixture.uart_control();

        // When: close is called.
        let result = control.close();

        // Then: It succeeds and does nothing.
        expect_that!(result, ok(anything()));
        Ok(())
    }

    // --- set_skip_suspend Tests ---

    #[googletest::test]
    fn test_set_skip_suspend_true_writes_eight() -> TestResult {
        // Given: A TermiosUartControl.
        let fixture = TestFixture::new(false)?;
        let control = fixture.uart_control();

        // When: set_skip_suspend is called with true.
        let result = control.set_skip_suspend(true);

        // Then: The operation succeeds, and "8" is written to the uart_ctrl_node file.
        expect_that!(result, ok(anything()));
        let content = fs::read_to_string(&fixture.uart_ctrl_node)?;
        expect_that!(content, eq("8"));
        Ok(())
    }

    #[googletest::test]
    fn test_set_skip_suspend_false_writes_nine() -> TestResult {
        // Given: A TermiosUartControl.
        let fixture = TestFixture::new(false)?;
        let control = fixture.uart_control();

        // When: set_skip_suspend is called with false.
        let result = control.set_skip_suspend(false);

        // Then: The operation succeeds, and "9" is written to the uart_ctrl_node file.
        expect_that!(result, ok(anything()));
        let content = fs::read_to_string(&fixture.uart_ctrl_node)?;
        expect_that!(content, eq("9"));
        Ok(())
    }

    #[googletest::test]
    fn test_set_skip_suspend_write_error() -> TestResult {
        // Given: A TermiosUartControl, but the uart_ctrl_node file has been deleted.
        let fixture = TestFixture::new(false)?;
        let control = fixture.uart_control();
        fs::remove_file(&fixture.uart_ctrl_node)?;

        // When: set_skip_suspend is called.
        let result = control.set_skip_suspend(true);

        // Then: The operation fails.
        expect_that!(result, err(anything()));
        Ok(())
    }

    // --- update_baud_rate Tests ---

    #[googletest::test]
    fn test_update_baud_rate_to_115200_success() -> TestResult {
        // Given: A TermiosUartControl and an open PTY slave port FD.
        let fixture = TestFixture::new(true)?;
        let control = fixture.uart_control();
        let pty_slave_ref = fixture.pty_slave.as_ref().ok_or("pty_slave is missing")?;

        // When: update_baud_rate is called with BaudRate::Rate115200.
        let result = control.update_baud_rate(pty_slave_ref.as_fd(), BaudRate::Rate115200);

        // Then: The operation succeeds and the port speed is configured to 115200.
        expect_that!(result, ok(anything()));
        let tty_attrs = termios::tcgetattr(pty_slave_ref.as_fd())?;
        let speed = termios::cfgetospeed(&tty_attrs);
        expect_that!(speed, eq(NixBaudRate::B115200));
        Ok(())
    }

    #[googletest::test]
    fn test_update_baud_rate_to_3000000_success() -> TestResult {
        // Given: A TermiosUartControl and an open PTY slave port FD.
        let fixture = TestFixture::new(true)?;
        let control = fixture.uart_control();
        let pty_slave_ref = fixture.pty_slave.as_ref().ok_or("pty_slave is missing")?;

        // When: update_baud_rate is called with BaudRate::Rate3000000.
        let result = control.update_baud_rate(pty_slave_ref.as_fd(), BaudRate::Rate3000000);

        // Then: The operation succeeds and the port speed is configured to 3000000.
        expect_that!(result, ok(anything()));
        let tty_attrs = termios::tcgetattr(pty_slave_ref.as_fd())?;
        let speed = termios::cfgetospeed(&tty_attrs);
        expect_that!(speed, eq(NixBaudRate::B3000000));
        Ok(())
    }

    #[googletest::test]
    fn test_update_baud_rate_to_4000000_success() -> TestResult {
        // Given: A TermiosUartControl and an open PTY slave port FD.
        let fixture = TestFixture::new(true)?;
        let control = fixture.uart_control();
        let pty_slave_ref = fixture.pty_slave.as_ref().ok_or("pty_slave is missing")?;

        // When: update_baud_rate is called with BaudRate::Rate4000000.
        let result = control.update_baud_rate(pty_slave_ref.as_fd(), BaudRate::Rate4000000);

        // Then: The operation succeeds and the port speed is configured to 4000000.
        expect_that!(result, ok(anything()));
        let tty_attrs = termios::tcgetattr(pty_slave_ref.as_fd())?;
        let speed = termios::cfgetospeed(&tty_attrs);
        expect_that!(speed, eq(NixBaudRate::B4000000));
        Ok(())
    }

    #[googletest::test]
    fn test_update_baud_rate_unsupported_rate_fails_with_hardware_error() -> TestResult {
        // Given: A TermiosUartControl and an open PTY slave port FD.
        let fixture = TestFixture::new(true)?;
        let control = fixture.uart_control();
        let pty_slave_ref = fixture.pty_slave.as_ref().ok_or("pty_slave is missing")?;

        // When: update_baud_rate is called with an unsupported baud rate (e.g., Rate6000000).
        let result = control.update_baud_rate(pty_slave_ref.as_fd(), BaudRate::Rate6000000);

        // Then: The operation fails with a HardwareError.
        expect_that!(result, err(anything()));
        Ok(())
    }

    #[googletest::test]
    fn test_update_baud_rate_non_tty_fails_with_io_error() -> TestResult {
        // Given: A TermiosUartControl and a regular file FD (non-TTY).
        let fixture = TestFixture::new(false)?;
        let control = fixture.uart_control();

        let regular_file = OpenOptions::new().read(true).open(&fixture.port_path)?;

        // When: update_baud_rate is called on the regular file FD.
        let result = control.update_baud_rate(regular_file.as_fd(), BaudRate::Rate115200);

        // Then: The operation fails with an IoError (ENOTTY).
        expect_that!(result, err(anything()));
        Ok(())
    }
}
