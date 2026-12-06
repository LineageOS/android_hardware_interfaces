/*
 * Copyright 2020 The Android Open Source Project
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

package android.hardware.authsecret;

/**
 * This security HAL supports Insider Attacker Resistance (IAR) by allowing the
 * vendor secure firmware containing the Weaver implementation to require user
 * authorization before accepting updates to itself.
 */
@VintfStability
interface IAuthSecret {
    /**
     * This method is called with a high-entropy secret value when a user (that
     * is permitted to authorize secure firmware updates) is unlocked using a
     * "strong" mechanism, i.e. a mechanism that also unlocks Credential
     * Encrypted storage. This includes:
     *
     * - Authentication with Lock Screen Knowledge Factor (LSKF)
     * - Use of a secure passcode reset token, when previously set up
     * - Automatically at boot by resume-on-reboot, when previously set up
     * - Automatically at boot if the user has no screen lock
     *
     * Android cryptographically protects this secret such that it cannot be
     * recovered until one of the above events occurs, unless the secure
     * firmware is compromised.
     *
     * Secure firmware updates can be authorized either by user 0 only (on
     * devices that don't use headless system user mode), or by each full user
     * (on devices that use headless system user mode). The first case came
     * first historically, which is why this method has "PrimaryUserCredential"
     * in its name. However, it's now used in the second case too, with a shared
     * secret that's unlockable by each full user independently.
     *
     * On the first call to this method after a factory reset, a newly generated
     * secret is passed. The HAL must send this secret (or a value
     * cryptographically derived from it) to the secure firmware to cause it to
     * persistently enter a secure state. In this secure state, on subsequent
     * boots, the secure firmware rejects firmware updates until it receives the
     * same secret again.
     *
     * On later calls to this method, the HAL must send the secret (or a value
     * cryptographically derived from it) to the secure firmware, which
     * authorizes updates only if the secret is correct. All legitimate later
     * calls to this method pass the original secret.
     *
     * Upon factory reset, the secure firmware forgets the secret and any Weaver
     * values, and it starts accepting firmware updates again.
     *
     * Validation of the secret must occur in the secure firmware itself, not in
     * the HAL service process. To achieve this, the secret (or a value
     * cryptographically derived from it) must be stored in an area to which
     * only the secure firmware has access. The secure firmware must consider
     * the given secret to be correct only when it matches the original secret
     * both in length and contents. The secure firmware must not leak the
     * contents of the original secret via timing information.
     *
     * Legitimate calls to this method use a secret length of at least 16 bytes
     * and at most 64 bytes. The implementation should raise EX_ILLEGAL_ARGUMENT
     * for other lengths. Malicious calls may pass an arbitrary argument.
     *
     * @param secret the claimed firmware update authorization secret
     */
    oneway void setPrimaryUserCredential(in byte[] secret);
}
