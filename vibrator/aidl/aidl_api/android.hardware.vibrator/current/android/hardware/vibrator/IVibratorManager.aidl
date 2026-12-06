/*
 * Copyright (C) 2020 The Android Open Source Project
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
///////////////////////////////////////////////////////////////////////////////
// THIS FILE IS IMMUTABLE. DO NOT EDIT IN ANY CASE.                          //
///////////////////////////////////////////////////////////////////////////////

// This file is a snapshot of an AIDL file. Do not edit it manually. There are
// two cases:
// 1). this is a frozen version file - do not edit this in any case.
// 2). this is a 'current' file. If you make a backwards compatible change to
//     the interface (from the latest frozen version), the build system will
//     prompt you to update this file with `m <name>-update-api`.
//
// You must not make a backward incompatible change to any AIDL file built
// with the aidl_interface module type with versions property set. The module
// type is used to build AIDL files in a way that they can be used across
// independently updatable components of the system. If a device is shipped
// with such a backward incompatible change, it has a high risk of breaking
// later when a module using the interface is updated, e.g., Mainline modules.

package android.hardware.vibrator;
@VintfStability
interface IVibratorManager {
  int getCapabilities();
  int[] getVibratorIds();
  android.hardware.vibrator.IVibrator getVibrator(in int vibratorId);
  void prepareSynced(in int[] vibratorIds);
  void triggerSynced(in @nullable android.hardware.vibrator.IVibratorCallback callback);
  void cancelSynced();
  android.hardware.vibrator.IVibrationSession startSession(in int[] vibratorIds, in android.hardware.vibrator.VibrationSessionConfig config, in @nullable android.hardware.vibrator.IVibratorCallback callback);
  void clearSessions();
  android.hardware.vibrator.HapticGeneratorSession startHapticGeneratorSession(in int[] vibratorIds, in android.hardware.vibrator.HapticGeneratorConfig config, in @nullable android.hardware.vibrator.IVibratorCallback callback);
  void setVibrationMetadata(in android.hardware.vibrator.VibrationMetadata[] metadata);
  const int CAP_SYNC = (1 << 0) /* 1 */;
  const int CAP_PREPARE_ON = (1 << 1) /* 2 */;
  const int CAP_PREPARE_PERFORM = (1 << 2) /* 4 */;
  const int CAP_PREPARE_COMPOSE = (1 << 3) /* 8 */;
  const int CAP_MIXED_TRIGGER_ON = (1 << 4) /* 16 */;
  const int CAP_MIXED_TRIGGER_PERFORM = (1 << 5) /* 32 */;
  const int CAP_MIXED_TRIGGER_COMPOSE = (1 << 6) /* 64 */;
  const int CAP_TRIGGER_CALLBACK = (1 << 7) /* 128 */;
  const int CAP_START_SESSIONS = (1 << 8) /* 256 */;
  const int CAP_HAPTIC_GENERATOR = (1 << 9) /* 512 */;
  const int CAP_CONTEXT_AWARE_VIBRATION = (1 << 10) /* 1024 */;
}
