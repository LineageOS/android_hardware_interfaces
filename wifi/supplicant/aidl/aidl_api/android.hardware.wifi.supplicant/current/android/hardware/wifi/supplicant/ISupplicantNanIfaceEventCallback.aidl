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
interface ISupplicantNanIfaceEventCallback {
  oneway void eventClusterEvent(in android.hardware.wifi.supplicant.NanClusterEventInd event);
  oneway void eventMatch(in android.hardware.wifi.supplicant.NanMatchInd event);
  oneway void eventMatchExpired(in byte discoverySessionId, in int peerId);
  oneway void eventPublishTerminated(in byte sessionId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void eventSubscribeTerminated(in byte sessionId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void eventTransmitFollowup(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void eventFollowupReceived(in android.hardware.wifi.supplicant.NanFollowupReceivedInd event);
  oneway void eventBootstrappingRequest(in android.hardware.wifi.supplicant.NanBootstrappingRequestInd event);
  oneway void eventBootstrappingConfirm(in android.hardware.wifi.supplicant.NanBootstrappingConfirmInd event);
  oneway void eventPairingRequest(in android.hardware.wifi.supplicant.NanPairingRequestInd event);
  oneway void eventPairingConfirm(in android.hardware.wifi.supplicant.NanPairingConfirmInd event);
  oneway void eventPairingSecurityAssociationReceived(in int discoverySessionId, in int pairingInstanceId, in android.hardware.wifi.supplicant.NpkSecurityAssociation npksa);
  oneway void eventDataPathConfirm(in android.hardware.wifi.supplicant.NanDataPathConfirmInd event);
  oneway void eventDataPathRequest(in android.hardware.wifi.supplicant.NanDataPathRequestInd event);
  oneway void eventDataPathTerminated(in int ndpInstanceId);
  oneway void eventPeerScheduleUpdated(in byte[6] peerDiscMacAddr, in android.hardware.wifi.supplicant.NanSchedule[] schedules);
  oneway void notifyCapabilitiesResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status, in android.hardware.wifi.supplicant.NanCapabilities capabilities);
  oneway void notifyConfigResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyCreateDataInterfaceResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyDeleteDataInterfaceResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyEnableResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyDisableResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyStartPublishResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status, in byte sessionId);
  oneway void notifyStartSubscribeResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status, in byte sessionId);
  oneway void notifyStopPublishResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyStopSubscribeResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyTransmitFollowupResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyInitiateBootstrappingResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status, in int bootstrappingInstanceId);
  oneway void notifyRespondToBootstrappingIndicationResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyInitiatePairingResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status, in int pairingInstanceId);
  oneway void notifyRespondToPairingIndicationResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyTerminatePairingResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyInitiateDataPathResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status, in int ndpInstanceId);
  oneway void notifyRespondToDataPathIndicationResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyTerminateDataPathResponse(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
  oneway void notifyScheduleUpdated(in int cmdId, in android.hardware.wifi.supplicant.NanStatus status);
}
