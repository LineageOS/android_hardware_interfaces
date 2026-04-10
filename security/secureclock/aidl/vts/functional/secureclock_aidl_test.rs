//
// Copyright (C) 2026 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//

use android_hardware_security_secureclock::aidl::android::hardware::security::secureclock::{
    ISecureClock::ISecureClock, TimeStampToken::TimeStampToken,
};
use binder::Strong;
use rdroidtest::rdroidtest;
use std::time::{Duration, Instant};

const SECURE_CLOCK_INTERFACE_NAME: &str = "android.hardware.security.secureclock.ISecureClock";
const SLEEP_DURATION: Duration = Duration::from_millis(200);
const MAX_ALLOWED_LATENCY_MS: u64 = 100;
const CLOCK_SLOP_MS: u64 = 20;

fn get_instances() -> Vec<(String, String)> {
    binder::get_declared_instances(SECURE_CLOCK_INTERFACE_NAME)
        .unwrap_or_default()
        .into_iter()
        .map(|s| (s.clone(), s))
        .collect()
}

struct SecureClock {
    aidl: Strong<dyn ISecureClock>,
    instance: String,
}

impl SecureClock {
    fn new(instance_name: &str) -> Self {
        let fullname = format!("{SECURE_CLOCK_INTERFACE_NAME}/{instance_name}");
        Self {
            aidl: binder::get_interface(&fullname)
                .unwrap_or_else(|e| panic!("Failed to connect to {fullname}: {e:?}")),
            instance: instance_name.to_string(),
        }
    }

    fn generate_and_check(&self, challenge: i64) -> TimeStampToken {
        let token = self.aidl.generateTimeStamp(challenge).unwrap_or_else(|e| {
            panic!(
                "generateTimeStamp failed for challenge {challenge} on instance {}: {e:?}",
                self.instance
            )
        });

        assert_eq!(
            token.challenge, challenge,
            "Challenge mismatch for instance {}",
            self.instance
        );
        assert!(
            token.timestamp.milliSeconds > 0,
            "Timestamp should be non-zero for instance {}",
            self.instance
        );
        assert_eq!(
            token.mac.len(),
            32,
            "MAC length should be 32 for instance {}",
            self.instance
        );
        token
    }
}

#[rdroidtest(get_instances())]
fn test_creation(instance: String) {
    let secure_clock = SecureClock::new(&instance);

    let token1 = secure_clock.generate_and_check(1);
    let time_before = Instant::now();

    std::thread::sleep(SLEEP_DURATION);

    let token2 = secure_clock.generate_and_check(2);
    let time_after = Instant::now();

    validate_tokens_and_temporal_advancement(&token1, time_before, &token2, time_after);
}

#[rdroidtest(get_instances())]
fn mac_changes_on_changing_timestamp(instance: String) {
    let secure_clock = SecureClock::new(&instance);

    let token1 = secure_clock.generate_and_check(0);
    let time_before = Instant::now();

    std::thread::sleep(SLEEP_DURATION);

    let token2 = secure_clock.generate_and_check(0);
    let time_after = Instant::now();

    validate_tokens_and_temporal_advancement(&token1, time_before, &token2, time_after);
}

fn validate_tokens_and_temporal_advancement(
    token1: &TimeStampToken,
    time_before: Instant,
    token2: &TimeStampToken,
    time_after: Instant,
) {
    let host_time_delta = time_after.duration_since(time_before).as_millis() as u64;
    let sleep_ms = SLEEP_DURATION.as_millis() as u64;

    assert!(
        host_time_delta >= sleep_ms,
        "Host clock did not advance by at least the sleep duration ({sleep_ms}ms)"
    );
    assert!(
        host_time_delta <= sleep_ms + MAX_ALLOWED_LATENCY_MS,
        "Excessive latency detected: {}ms (max allowed: {MAX_ALLOWED_LATENCY_MS}ms)",
        host_time_delta - sleep_ms
    );

    assert!(
        token2.timestamp.milliSeconds >= token1.timestamp.milliSeconds,
        "Secure clock did not advance: {} -> {}",
        token1.timestamp.milliSeconds,
        token2.timestamp.milliSeconds
    );

    let ta_time_delta = (token2.timestamp.milliSeconds - token1.timestamp.milliSeconds) as u64;

    assert!(
        host_time_delta <= ta_time_delta + CLOCK_SLOP_MS,
        "Secure clock is lagging host clock significantly (host delta: {host_time_delta}ms, secure delta: {ta_time_delta}ms)"
    );
    assert!(
        ta_time_delta <= host_time_delta + CLOCK_SLOP_MS,
        "Secure clock is leading host clock significantly (host delta: {host_time_delta}ms, secure delta: {ta_time_delta}ms)"
    );

    assert_eq!(token1.mac.len(), token2.mac.len());
    assert_ne!(token1.mac, token2.mac, "MAC should change when timestamp/challenge changes");
}


rdroidtest::test_main!();
