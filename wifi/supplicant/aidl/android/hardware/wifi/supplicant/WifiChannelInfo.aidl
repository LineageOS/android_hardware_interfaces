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

import android.hardware.wifi.supplicant.WifiChannelWidthInMhz;

/**
 * Channel information.
 */
@VintfStability
parcelable WifiChannelInfo {
    /**
     * Channel width (20, 40, 80, 80+80, 160, 320).
     */
    WifiChannelWidthInMhz width;

    /**
     * Primary 20 MHz channel.
     */
    int centerFreqMhz;

    /**
     * Center frequency (MHz) of the first frequency segment.
     * For contiguous channel widths (20, 40, 80, 160, 320 MHz),
     * this is the center frequency of the channel.
     * For non-contiguous channel widths (80+80 or 160+160 MHz),
     * this is the center frequency of the primary frequency segment.
     */
    int centerFreq0Mhz;

    /**
     * Center frequency (MHz) of the second frequency segment.
     * Only used for non-contiguous channel widths (e.g. 80+80 or 160+160 MHz).
     * For contiguous channel widths, this field is set to 0.
     */
    int centerFreq1Mhz;

    /**
     * Number of spatial streams used in the channel.
     */
    int numSpatialStreams;
}
