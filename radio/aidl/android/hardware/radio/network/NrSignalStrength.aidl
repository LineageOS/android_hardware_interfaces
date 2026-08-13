/*
 * Copyright (C) 2021 The Android Open Source Project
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

package android.hardware.radio.network;

import android.hardware.radio.RadioConst;

/** @hide */
@VintfStability
@JavaDerive(toString=true)
@RustDerive(Clone=true, Eq=true, PartialEq=true)
parcelable NrSignalStrength {
    /**
     * SS reference signal received power, multiplied by -1.
     * Reference: 3GPP TS 38.215.
     * Range [44, 140], RadioConst:VALUE_UNAVAILABLE means invalid/unreported.
     */
    int ssRsrp;
    /**
     * SS reference signal received quality, multiplied by -1.
     * Reference: 3GPP TS 38.215, 3GPP TS 38.133 section 10.
     * Range [-20 dB, 43 dB], RadioConst:VALUE_UNAVAILABLE means invalid/unreported.
     */
    int ssRsrq;
    /**
     * SS signal-to-noise and interference ratio.
     * Reference: 3GPP TS 38.215 section 5.1.*, 3GPP TS 38.133 section 10.1.16.1.
     * Range [-23, 40], RadioConst:VALUE_UNAVAILABLE means invalid/unreported.
     */
    int ssSinr;
    /**
     * CSI reference signal received power, multiplied by -1.
     * Reference: 3GPP TS 38.215.
     * Range [44, 140], RadioConst:VALUE_UNAVAILABLE means invalid/unreported.
     */
    int csiRsrp;
    /**
     * CSI reference signal received quality, multiplied by -1.
     * Reference: 3GPP TS 38.215.
     * Range [3, 20], RadioConst:VALUE_UNAVAILABLE means invalid/unreported.
     */
    int csiRsrq;
    /**
     * CSI signal-to-noise and interference ratio.
     * Reference: 3GPP TS 138.215 section 5.1.*, 3GPP TS 38.133 section 10.1.16.1.
     * Range [-23, 40], RadioConst:VALUE_UNAVAILABLE means invalid/unreported.
     */
    int csiSinr;
    /**
     * CSI channel quality indicator (CQI) table index. There are multiple CQI tables.
     * The definition of CQI in each table is different.
     * Reference: 3GPP TS 138.214 section 5.2.2.1.
     * Range [1, 3], RadioConst:VALUE_UNAVAILABLE means invalid/unreported.
     */
    int csiCqiTableIndex;
    /**
     * CSI channel quality indicator (CQI) for all subbands. If the CQI report is for the entire
     * wideband, a single CQI index is provided. If the CQI report is for all subbands, one CQI
     * index is provided for each subband, in ascending order of subband index. If CQI is not
     * available, the CQI report is empty.
     * Reference: 3GPP TS 138.214 section 5.2.2.1.
     * Range [0, 15], RadioConst:VALUE_UNAVAILABLE_BYTE means invalid/unreported.
     */
    byte[] csiCqiReport;
    /**
     * Timing advance for a one way trip from cell to device.
     * Note: This value represents the raw 3GPP TS 38.213 Section 4.2 Timing Advance
     * command index (T_A), not physical microseconds.
     *
     * Range: 0 to 3846 (raw index).
     * RadioConst:VALUE_UNAVAILABLE denotes invalid/unreported value.
     * Reference: 3GPP TS 38.213 section 4.2
     */
    int timingAdvance = RadioConst.VALUE_UNAVAILABLE;
}
