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

/**
 * Represents the intent or context of a vibration playback.
 *
 * Mapped directly from standard android.os.VibrationAttributes. Usage constants defined in:
 * frameworks/base/core/java/android/os/VibrationAttributes.java
 *
 * The enum values are derived via bitwise OR mapping of class and usage offsets:
 *   Usage = (Category Offset) | (Usage Class)
 * Refer to VibrationAttributes.java for constant values (e.g., USAGE_RINGTONE = 0x21).
 *
 * Note on Design: The HAL API defines specific leaf usages (e.g., RINGTONE, TOUCH) rather than
 * broad classes (e.g., ALARM, FEEDBACK). The system framework uses the class to enforce global
 * policies (such as Do Not Disturb bypass), whereas the HAL driver only requires the specific
 * intent (Usage). If class-level categories are needed by the hardware/driver, they can be derived
 * implicitly in C++ by masking the usage value with 0x0F (e.g., static_cast<int>(usage) & 0x0F).
 */
@VintfStability
enum VibrationUsage {
    UNKNOWN = 0x0,
    ALARM = 0x11,
    RINGTONE = 0x21,
    NOTIFICATION = 0x31,
    COMMUNICATION_REQUEST = 0x41,
    TOUCH = 0x12,
    PHYSICAL_EMULATION = 0x22,
    HARDWARE_FEEDBACK = 0x32,
    ACCESSIBILITY = 0x42,
    IME_FEEDBACK = 0x52,
    GESTURE_INPUT = 0x62,
    MEDIA = 0x13,
}
