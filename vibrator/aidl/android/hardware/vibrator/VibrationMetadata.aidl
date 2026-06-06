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

package android.hardware.vibrator;

import android.hardware.vibrator.VibrationUsage;

@VintfStability
parcelable VibrationMetadata {
    /**
     * Bitmask of target vibrator IDs to which this context applies.
     *
     * Each bit index corresponds directly to the ID of the physical vibrator (i.e., the
     * values returned by IVibratorManager.getVibratorIds()).
     *
     * Note: Targeted vibrator IDs must fall within the range [0, 31] due to the 32-bit bitmask
     * representation. A vibrator ID outside this range is not supported by the bitmask context.
     *
     * Examples:
     * - Set to 0 to apply as a wildcard/global fallback context for ALL active vibrators.
     * - Set to (1 << 0) = 1 to target only the vibrator with ID 0.
     * - Set to (1 << 1) = 2 to target only the vibrator with ID 1.
     * - Set to (1 << 0) | (1 << 1) = 3 to target both vibrators with IDs 0 and 1.
     */
    int vibratorMask;

    /**
     * The high-level intent of the vibration, representing the application-level haptic context.
     * The integer value maps to standard android.os.VibrationAttributes.Usage constants.
     *
     * Refer to:
     * - SDK Reference: https://developer.android.com/reference/android/os/VibrationAttributes
     * - AOSP Source: frameworks/base/core/java/android/os/VibrationAttributes.java
     */
    VibrationUsage usage;

    /**
     * Extension point for OEM-specific parameters.
     */
    ParcelableHolder extension;
}
