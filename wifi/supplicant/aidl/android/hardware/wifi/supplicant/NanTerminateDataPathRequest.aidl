/*
 * Copyright (C) 2026 The Android Open Source Project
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

package android.hardware.wifi.supplicant;

/**
 * Data-path (NDP) termination request.
 */
@VintfStability
parcelable NanTerminateDataPathRequest {
    /**
     * Data-path instance ID to be terminated.
     */
    int ndpInstanceId;

    /**
     * MAC address of the peer. This is the MAC address of the peer's
     * management/discovery NAN interface.
     */
    byte[6] peerDiscMacAddr;

    /**
     * MAC address of the data interface that initiated the data-path.
     */
    byte[6] ndiInitMac;
}
