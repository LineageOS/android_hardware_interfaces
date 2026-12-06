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
import android.hardware.wifi.supplicant.NanBandSpecificConfig;

/**
 * Configuration parameters of NAN. Used when enabling and re-configuring a NAN cluster.
 */
@VintfStability
parcelable NanConfigRequest {
    /**
     * Master preference of this device.
     * NAN Spec: Master Indication Attribute / Master Preference
     */
    byte masterPref;

    /**
     * Number of samples used to calculate RSSI.
     */
    char rssiWindowSize;

    /**
     * Optional vendor-specific parameters. Null value indicates that no vendor data is provided.
     */
    @nullable OuiKeyedData[] vendorData;

    /**
     * Controls whether NAN RTT (ranging) is permitted. Global flag on any NAN RTT operations are
     * allowed. Controls ranging in the context of discovery as well as direct RTT.
     */
    boolean enableRanging;

    /**
     * Controls whether NAN instant communication mode is enabled.
     */
    boolean enableInstantCommunicationMode;

    /**
     * Controls which channel NAN instant communication mode operates on.
     */
    int instantModeChannel;

    /**
     * Controls which cluster to join.
     */
    byte[6] clusterId;
}
