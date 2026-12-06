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

import android.hardware.wifi.common.OuiKeyedData;
import android.hardware.wifi.supplicant.NanPairingRequestType;
import android.hardware.wifi.supplicant.NanStatus;
import android.hardware.wifi.supplicant.NpkSecurityAssociation;

/**
 * NAN pairing confirmation indication structure. Event indication is received on both initiator
 * and responder side when negotiation for a pairing finishes on success or failure.
 * See Wi-Fi Aware R4.0 section 7.6.1.4
 */
@VintfStability
parcelable NanPairingConfirmInd {
    /**
     * ID of the pairing session.
     */
    int pairingInstanceId;

    /**
     * Indicates whether the pairing setup succeeded (true) or failed (false).
     */
    boolean pairingSuccess;

    /**
     * Failure reason if |pairingSuccess| is false.
     */
    NanStatus status;

    /**
     * Indicates if the pairing session is for setup or verification.
     */
    NanPairingRequestType requestType;

    /**
     * Whether should cache the negotiated NIK/NPK for future verification.
     */
    boolean enablePairingCache;

    /**
     * Optional vendor-specific parameters. Null value indicates that no vendor data is provided.
     */
    @nullable OuiKeyedData[] vendorData;
}
