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

package android.hardware.wifi.supplicant;
@VintfStability
parcelable NanCapabilities {
  int maxPublishes;
  int maxSubscribes;
  int maxServiceNameLenBytes;
  int maxMatchFilterLenBytes;
  int maxServiceSpecificInfoLenBytes;
  int maxExtendedServiceSpecificInfoLenBytes;
  int maxNdiInterfaces;
  int maxNdpSessions;
  int maxAppInfoLenBytes;
  int supportedCipherSuites;
  boolean instantCommunicationModeSupportFlag;
  boolean supportsPairing;
  boolean supportsSuspension;
  boolean supportsPeriodicRanging;
  android.hardware.wifi.supplicant.NanCapabilities.RttBw maxSupportedBandwidth;
  int maxNumRxChainsSupported;
  @Backing(type="int")
  enum RttBw {
    BW_UNSPECIFIED = 0x0,
    BW_5MHZ = 0x01,
    BW_10MHZ = 0x02,
    BW_20MHZ = 0x04,
    BW_40MHZ = 0x08,
    BW_80MHZ = 0x10,
    BW_160MHZ = 0x20,
    BW_320MHZ = 0x40,
  }
}
