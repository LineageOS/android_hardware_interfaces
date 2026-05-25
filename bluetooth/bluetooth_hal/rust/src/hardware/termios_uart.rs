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
