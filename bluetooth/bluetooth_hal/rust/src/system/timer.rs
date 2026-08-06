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

#![allow(dead_code)]

//! Bluetooth HAL Hardware-Backed Linux Kernel Timer Module.
//!
//! Implements an asynchronous timer manager backed by Linux kernel `timerfd` syscalls,
//! utilizing `CLOCK_BOOTTIME_ALARM` in production to continue timing across system suspend
//! and awaken the device upon expiration. In unit tests, `CLOCK_BOOTTIME` is utilized to
//! accommodate unprivileged host testing environments.

use nix::sys::time::TimeSpec;
use nix::sys::timerfd::{
    ClockId, Expiration, TimerFd as NixTimerFd, TimerFlags, TimerSetTimeFlags,
};
use std::collections::{BTreeSet, HashMap};
use std::io;
use std::os::unix::io::{AsFd, AsRawFd, RawFd};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::io::unix::AsyncFd;
use tokio::sync::watch;

fn get_alarm_clock_id() -> ClockId {
    #[cfg(test)]
    {
        ClockId::CLOCK_BOOTTIME
    }
    #[cfg(not(test))]
    {
        ClockId::CLOCK_BOOTTIME_ALARM
    }
}

fn boottime_now() -> Duration {
    match nix::time::clock_gettime(nix::time::ClockId::CLOCK_BOOTTIME) {
        Ok(ts) => Duration::new(ts.tv_sec() as u64, ts.tv_nsec() as u32),
        Err(_) => Duration::ZERO,
    }
}

pub(crate) struct TimerFd(NixTimerFd);

impl TimerFd {
    pub(crate) fn new() -> io::Result<Self> {
        let clock_id = get_alarm_clock_id();
        let flags = TimerFlags::TFD_NONBLOCK | TimerFlags::TFD_CLOEXEC;
        log::debug!("TimerFd::new() attempting timerfd_create with clock_id={clock_id:?}");
        match NixTimerFd::new(clock_id, flags) {
            Ok(tfd) => {
                log::debug!("timerfd_create succeeded");
                Ok(Self(tfd))
            }
            Err(err) => {
                log::warn!("timerfd_create clock_id={clock_id:?} failed: {err:?}");
                if clock_id == ClockId::CLOCK_BOOTTIME_ALARM {
                    log::warn!(
                        "timerfd_create with CLOCK_BOOTTIME_ALARM returned {err:?}. \
                         Falling back to CLOCK_BOOTTIME."
                    );
                    match NixTimerFd::new(ClockId::CLOCK_BOOTTIME, flags) {
                        Ok(fallback_tfd) => {
                            log::debug!("timerfd_create CLOCK_BOOTTIME fallback succeeded");
                            Ok(Self(fallback_tfd))
                        }
                        Err(fallback_err) => {
                            log::error!(
                                "timerfd_create CLOCK_BOOTTIME fallback failed: {fallback_err:?}"
                            );
                            Err(io::Error::from_raw_os_error(fallback_err as i32))
                        }
                    }
                } else {
                    Err(io::Error::from_raw_os_error(err as i32))
                }
            }
        }
    }

    pub fn arm(&self, delay: Duration) -> io::Result<()> {
        let duration = if delay.is_zero() { Duration::from_nanos(1) } else { delay };
        let spec = TimeSpec::from_duration(duration);
        self.0
            .set(Expiration::OneShot(spec), TimerSetTimeFlags::empty())
            .map_err(|err| io::Error::from_raw_os_error(err as i32))
    }

    pub fn disarm(&self) -> io::Result<()> {
        self.0.unset().map_err(|err| io::Error::from_raw_os_error(err as i32))
    }

    pub fn read_expirations(&self) -> io::Result<u64> {
        let mut buf = [0u8; 8];
        match nix::unistd::read(self.0.as_fd(), &mut buf) {
            Ok(8) => Ok(u64::from_ne_bytes(buf)),
            Ok(_) => Err(io::Error::new(io::ErrorKind::UnexpectedEof, "partial read from timerfd")),
            Err(err) => Err(io::Error::from_raw_os_error(err as i32)),
        }
    }
}

impl AsRawFd for TimerFd {
    fn as_raw_fd(&self) -> RawFd {
        self.0.as_fd().as_raw_fd()
    }
}

/// Type alias for one-shot timer callback tasks.
pub type TimerTask = Box<dyn FnOnce() + Send + 'static>;

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
struct ExpirationKey {
    expires_at: Duration,
    timer_id: usize,
}

struct TimerState {
    ordered_events: BTreeSet<ExpirationKey>,
    active_timers: HashMap<usize, (ExpirationKey, TimerTask)>,
    async_timer_fd: Arc<AsyncFd<TimerFd>>,
    running: bool,
}

impl TimerState {
    fn new(async_timer_fd: Arc<AsyncFd<TimerFd>>) -> Self {
        Self {
            ordered_events: BTreeSet::new(),
            active_timers: HashMap::new(),
            async_timer_fd,
            running: true,
        }
    }

    fn reschedule_kernel_timer(&self) {
        let Some(first_key) = self.ordered_events.first() else {
            if let Err(err) = self.async_timer_fd.get_ref().disarm() {
                log::error!("Failed to disarm timerfd: {:?}", err);
            }
            return;
        };
        let now = boottime_now();
        let delay = if first_key.expires_at > now {
            first_key.expires_at.saturating_sub(now)
        } else {
            Duration::from_nanos(1)
        };
        if let Err(err) = self.async_timer_fd.get_ref().arm(delay) {
            log::error!("Failed to arm timerfd with delay {:?}: {:?}", delay, err);
        }
    }

    fn schedule(&mut self, timer_id: usize, delay: Duration, task: TimerTask) -> bool {
        if !self.running {
            return false;
        }
        self.cancel_internal(timer_id);

        let expires_at = boottime_now() + delay;
        let key = ExpirationKey { expires_at, timer_id };
        self.ordered_events.insert(key);
        self.active_timers.insert(timer_id, (key, task));

        if self.ordered_events.first() == Some(&key) {
            self.reschedule_kernel_timer();
        }
        true
    }

    fn cancel_internal(&mut self, timer_id: usize) -> bool {
        let Some((existing_key, _)) = self.active_timers.remove(&timer_id) else {
            return false;
        };
        let was_earliest = self.ordered_events.first() == Some(&existing_key);
        self.ordered_events.remove(&existing_key);

        if was_earliest {
            self.reschedule_kernel_timer();
        }
        true
    }

    fn is_scheduled(&self, timer_id: usize) -> bool {
        self.active_timers.contains_key(&timer_id)
    }

    fn take_expired_tasks(&mut self) -> Vec<TimerTask> {
        let now = boottime_now();
        let mut expired_tasks = Vec::new();

        while let Some(&first) = self.ordered_events.first() {
            if first.expires_at <= now {
                self.ordered_events.remove(&first);
                if let Some((_, task)) = self.active_timers.remove(&first.timer_id) {
                    expired_tasks.push(task);
                }
            } else {
                break;
            }
        }

        self.reschedule_kernel_timer();
        expired_tasks
    }

    fn clear(&mut self) {
        self.running = false;
        self.ordered_events.clear();
        self.active_timers.clear();
        if let Err(err) = self.async_timer_fd.get_ref().disarm() {
            log::error!("Failed to disarm timerfd on clear: {:?}", err);
        }
    }
}

/// Managing service for scheduled hardware timers using Tokio async epoll reactivity.
pub struct TimerManager {
    shared_state: Arc<Mutex<TimerState>>,
    next_timer_id: AtomicUsize,
    shutdown_sender: Option<watch::Sender<bool>>,
}

impl TimerManager {
    /// Creates a new `TimerManager` backed by an asynchronous Linux kernel timer descriptor.
    pub(crate) fn new() -> io::Result<Self> {
        log::debug!("TimerManager::new() starting");
        let raw_fd = TimerFd::new().map_err(|err| {
            log::error!("TimerFd::new() failed: {err:?}");
            err
        })?;
        log::debug!("Creating AsyncFd in TimerManager::new()");
        let async_timer_fd = Arc::new(AsyncFd::new(raw_fd).map_err(|err| {
            log::error!("AsyncFd::new(raw_fd) failed: {err:?}");
            err
        })?);
        log::debug!("TimerManager::new() successfully created AsyncFd");
        let shared_state = Arc::new(Mutex::new(TimerState::new(Arc::clone(&async_timer_fd))));
        let (shutdown_sender, mut shutdown_receiver) = watch::channel(false);

        let state_for_loop = Arc::clone(&shared_state);
        let fd_for_loop = Arc::clone(&async_timer_fd);

        tokio::spawn(async move {
            loop {
                tokio::select! {
                    _ = shutdown_receiver.changed() => {
                        break;
                    }
                    guard = fd_for_loop.readable() => {
                        let Ok(mut read_guard) = guard else {
                            break;
                        };
                        match read_guard.try_io(|fd| fd.get_ref().read_expirations()) {
                            Ok(Ok(_expirations)) => {
                                let expired_tasks = {
                                    let mut state = state_for_loop
                                        .lock()
                                        .unwrap_or_else(|err| err.into_inner());
                                    state.take_expired_tasks()
                                };
                                for task in expired_tasks {
                                    tokio::spawn(async move {
                                        task();
                                    });
                                }
                            }
                            Ok(Err(err)) => {
                                log::error!("Failed to read expirations from timerfd: {:?}", err);
                            }
                            Err(_would_block) => {}
                        }
                    }
                }
            }
            let mut state = state_for_loop.lock().unwrap_or_else(|err| err.into_inner());
            state.clear();
        });

        Ok(Self {
            shared_state,
            next_timer_id: AtomicUsize::new(1),
            shutdown_sender: Some(shutdown_sender),
        })
    }

    /// Creates a new `Timer` handle associated with this manager.
    pub fn create(&self) -> Timer {
        let id = self.next_timer_id.fetch_add(1, Ordering::Relaxed);
        Timer { id, shared_state: Arc::clone(&self.shared_state) }
    }
}

impl Drop for TimerManager {
    fn drop(&mut self) {
        if let Some(shutdown_sender) = self.shutdown_sender.take() {
            let _ = shutdown_sender.send(true);
        }
    }
}

/// A handle representing an individual hardware-backed timer.
///
/// Automatically cancels the scheduled task upon being dropped.
pub struct Timer {
    id: usize,
    shared_state: Arc<Mutex<TimerState>>,
}

impl Timer {
    /// Schedules a task to execute after the specified delay.
    /// If a task is already scheduled on this timer, the previous task is canceled.
    pub fn schedule<F>(&self, task: F, delay: Duration) -> bool
    where
        F: FnOnce() + Send + 'static,
    {
        let mut state = self.shared_state.lock().unwrap_or_else(|err| err.into_inner());
        state.schedule(self.id, delay, Box::new(task))
    }

    /// Cancels any currently scheduled task on this timer.
    /// Returns `true` if a task was active and canceled, otherwise `false`.
    pub fn cancel(&self) -> bool {
        let mut state = self.shared_state.lock().unwrap_or_else(|err| err.into_inner());
        state.cancel_internal(self.id)
    }

    /// Checks if a task is currently scheduled and waiting to fire on this timer.
    pub fn is_scheduled(&self) -> bool {
        let state = self.shared_state.lock().unwrap_or_else(|err| err.into_inner());
        state.is_scheduled(self.id)
    }
}

impl Drop for Timer {
    fn drop(&mut self) {
        self.cancel();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tokio::sync::oneshot;

    #[tokio::test]
    async fn test_timer_schedule_and_fire() {
        let manager = TimerManager::new().expect("Failed to create TimerManager");
        let timer = manager.create();
        let (test_sender, test_receiver) = oneshot::channel();

        let scheduled = timer.schedule(
            move || {
                let _ = test_sender.send("fired");
            },
            Duration::from_millis(30),
        );
        assert_eq!(scheduled, true);
        assert_eq!(timer.is_scheduled(), true);

        let res = tokio::time::timeout(Duration::from_millis(150), test_receiver).await;
        assert_eq!(res.is_ok(), true);
        assert_eq!(timer.is_scheduled(), false);
    }

    #[tokio::test]
    async fn test_timer_cancel_prevents_firing() {
        let manager = TimerManager::new().expect("Failed to create TimerManager");
        let timer = manager.create();
        let sentinel = manager.create();
        let (fired_sender, mut fired_receiver) = oneshot::channel();
        let (sentinel_sender, sentinel_receiver) = oneshot::channel();

        timer.schedule(
            move || {
                let _ = fired_sender.send(());
            },
            Duration::from_millis(10),
        );
        assert_eq!(timer.is_scheduled(), true);

        let canceled = timer.cancel();
        assert_eq!(canceled, true);
        assert_eq!(timer.is_scheduled(), false);

        sentinel.schedule(
            move || {
                let _ = sentinel_sender.send(());
            },
            Duration::from_millis(15),
        );

        let res = tokio::time::timeout(Duration::from_millis(100), sentinel_receiver).await;
        assert_eq!(res.is_ok(), true);
        assert_eq!(fired_receiver.try_recv().is_err(), true);
    }

    #[tokio::test]
    async fn test_timer_reschedule_replaces_old_task() {
        let manager = TimerManager::new().expect("Failed to create TimerManager");
        let timer = manager.create();
        let (first_sender, mut first_receiver) = oneshot::channel();
        let (second_sender, second_receiver) = oneshot::channel();

        timer.schedule(
            move || {
                let _ = first_sender.send("first");
            },
            Duration::from_millis(50),
        );

        timer.schedule(
            move || {
                let _ = second_sender.send("second");
            },
            Duration::from_millis(10),
        );

        let res = tokio::time::timeout(Duration::from_millis(100), second_receiver).await;
        assert_eq!(res.is_ok(), true);
        assert_eq!(first_receiver.try_recv().is_err(), true);
    }

    #[tokio::test]
    async fn test_timer_raii_drop_cancels_task() {
        let manager = TimerManager::new().expect("Failed to create TimerManager");
        let sentinel = manager.create();
        let (fired_sender, mut fired_receiver) = oneshot::channel();
        let (sentinel_sender, sentinel_receiver) = oneshot::channel();

        {
            let timer = manager.create();
            timer.schedule(
                move || {
                    let _ = fired_sender.send(());
                },
                Duration::from_millis(10),
            );
        } // timer goes out of scope and calls cancel()

        sentinel.schedule(
            move || {
                let _ = sentinel_sender.send(());
            },
            Duration::from_millis(15),
        );

        let res = tokio::time::timeout(Duration::from_millis(100), sentinel_receiver).await;
        assert_eq!(res.is_ok(), true);
        assert_eq!(fired_receiver.try_recv().is_err(), true);
    }

    #[tokio::test]
    async fn test_timer_creation_from_manager() {
        let manager = TimerManager::new().expect("Failed to create TimerManager");
        let timer = manager.create();
        assert_eq!(timer.is_scheduled(), false);
    }

    #[tokio::test]
    async fn test_timer_schedule_zero_duration_fires_immediately() {
        let manager = TimerManager::new().expect("Failed to create TimerManager");
        let timer = manager.create();
        let (test_sender, test_receiver) = oneshot::channel();

        let scheduled = timer.schedule(
            move || {
                let _ = test_sender.send("immediate");
            },
            Duration::ZERO,
        );
        assert_eq!(scheduled, true);

        let res = tokio::time::timeout(Duration::from_millis(100), test_receiver).await;
        assert_eq!(res.is_ok(), true);
    }
}
