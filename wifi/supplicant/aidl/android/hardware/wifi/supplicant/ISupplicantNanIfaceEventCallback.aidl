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

import android.hardware.wifi.supplicant.NanBootstrappingConfirmInd;
import android.hardware.wifi.supplicant.NanBootstrappingRequestInd;
import android.hardware.wifi.supplicant.NanCapabilities;
import android.hardware.wifi.supplicant.NanClusterEventInd;
import android.hardware.wifi.supplicant.NanDataPathConfirmInd;
import android.hardware.wifi.supplicant.NanDataPathRequestInd;
import android.hardware.wifi.supplicant.NanDataPathScheduleUpdateInd;
import android.hardware.wifi.supplicant.NanFollowupReceivedInd;
import android.hardware.wifi.supplicant.NanMatchInd;
import android.hardware.wifi.supplicant.NanPairingConfirmInd;
import android.hardware.wifi.supplicant.NanPairingRequestInd;
import android.hardware.wifi.supplicant.NanSchedule;
import android.hardware.wifi.supplicant.NanStatus;
import android.hardware.wifi.supplicant.NpkSecurityAssociation;

/**
 * NAN Response and Asynchronous Event Callbacks.
 *
 * References to "NAN Spec" are to the Wi-Fi Alliance "Wi-Fi Neighbor Awareness Networking (NAN)
 * Technical Specification".
 */
@VintfStability
oneway interface ISupplicantNanIfaceEventCallback {
    /**
     * Callback indicating that a cluster event has been received.
     *
     * @param event NanClusterEventInd containing event details.
     */
    void eventClusterEvent(in NanClusterEventInd event);

    /**
     * Callback indicating that a match has occurred: i.e. a service has been discovered.
     *
     * @param event NanMatchInd containing event details.
     */
    void eventMatch(in NanMatchInd event);

    /**
     * Callback indicating that a previously discovered match (service) has expired.
     *
     * @param discoverySessionId Discovery session ID of the expired match.
     * @param peerId Peer ID of the expired match.
     */
    void eventMatchExpired(in byte discoverySessionId, in int peerId);

    /**
     * Callback indicating that an active publish session has terminated.
     *
     * @param sessionId Discovery session ID of the terminated session.
     * @param status NanStatus describing the reason for the session termination.
     *               Possible status codes are:
     *               |NanStatusCode.SUCCESS|
     *               |NanStatusCode.INTERNAL_FAILURE|
     */
    void eventPublishTerminated(in byte sessionId, in NanStatus status);

    /**
     * Callback indicating that an active subscribe session has terminated.
     *
     * @param sessionId Discovery session ID of the terminated session.
     * @param status NanStatus describing the reason for the session termination.
     *               Possible status codes are:
     *               |NanStatusCode.SUCCESS|
     *               |NanStatusCode.INTERNAL_FAILURE|
     */
    void eventSubscribeTerminated(in byte sessionId, in NanStatus status);

    /**
     * Callback providing status of a completed followup message transmit operation. Indicates the
     * response after the supplicant has attempted to send the followup message over-the-air.
     *
     * @param cmdId Command Id corresponding to the original |transmitFollowupRequest| request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.NO_OTA_ACK|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     */
    void eventTransmitFollowup(in int cmdId, in NanStatus status);

    /**
     * Callback indicating that a followup message has been received from a peer.
     *
     * @param event NanFollowupReceivedInd containing event details.
     */
    void eventFollowupReceived(in NanFollowupReceivedInd event);

    /**
     * Callback indicating that a NAN bootstrapping setup has been requested by an Initiator peer
     * (received by the intended Responder).
     *
     * @param event NanBootstrappingRequestInd containing event details.
     */
    void eventBootstrappingRequest(in NanBootstrappingRequestInd event);

    /**
     * Callback indicating that a NAN bootstrapping setup has been completed.
     * Received by Initiator.
     *
     * @param event NanBootstrappingConfirmInd containing event details.
     */
    void eventBootstrappingConfirm(in NanBootstrappingConfirmInd event);

    /**
     * Callback indicating that a NAN pairing setup/verification has been requested by an Initiator
     * peer (received by the intended Responder).
     *
     * @param event NanPairingRequestInd containing event details.
     */
    void eventPairingRequest(in NanPairingRequestInd event);

    /**
     * Callback indicating that a NAN pairing setup/verification has been completed. Received by
     * both Initiator and Responder.
     *
     * @param event NanPairingConfirmInd containing event details.
     */
    void eventPairingConfirm(in NanPairingConfirmInd event);

    /**
     * Callback indicating that a NAN identity key has been received after a pairing setup is
     * completed. Received by both Initiator and Responder.
     *
     * @param discoverySessionId Discovery session ID.
     * @param pairingInstanceId Pairing instance ID.
     * @param npksa NpkSecurityAssociation containing NPKSA details.
     */
    void eventPairingSecurityAssociationReceived(
            in int discoverySessionId, in int pairingInstanceId, in NpkSecurityAssociation npksa);

    /**
     * Callback indicating that a data-path (NDP) setup has been completed.
     * Received by both Initiator and Responder.
     *
     * @param event NanDataPathConfirmInd containing event details.
     */
    void eventDataPathConfirm(in NanDataPathConfirmInd event);

    /**
     * Callback indicating that a data-path (NDP) setup has been requested by an Initiator peer
     * (received by the intended Responder).
     *
     * @param event NanDataPathRequestInd containing event details.
     */
    void eventDataPathRequest(in NanDataPathRequestInd event);

    /**
     * Callback indicating that a list of data-paths (NDP) have been terminated.
     * Received by both Initiator and Responder.
     *
     * @param ndpInstanceId Data-path ID of the terminated data-path.
     */
    void eventDataPathTerminated(in int ndpInstanceId);

    /**
     * Callback indicating that a peer has changed its schedule
     *
     * @param ndpInstanceId Data-path ID peer
     * @param schedules New schedule from peer.
     */
    void eventPeerScheduleUpdated(in byte[6] peerDiscMacAddr, in NanSchedule[] schedules);

    /**
     * Callback invoked in response to a capability request
     * |ISupplicantNanIface.getCapabilitiesRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     * @param capabilities Capability data.
     */
    void notifyCapabilitiesResponse(
            in int cmdId, in NanStatus status, in NanCapabilities capabilities);

    /**
     * Callback invoked in response to a config request |ISupplicantNanIface.configRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     */
    void notifyConfigResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to a create data interface request
     * |ISupplicantNanIface.createDataInterfaceRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     */
    void notifyCreateDataInterfaceResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to a delete data interface request
     * |ISupplicantNanIface.deleteDataInterfaceRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     */
    void notifyDeleteDataInterfaceResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to an enable request |ISupplicantNanIface.enableRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.ALREADY_ENABLED|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.NAN_NOT_ALLOWED|
     */
    void notifyEnableResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to a disable request |ISupplicantNanIface.disableRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     */
    void notifyDisableResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked to notify the status of the start publish request from
     * |ISupplicantNanIface.startPublishRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.NO_RESOURCES_AVAILABLE|
     *        |NanStatusCode.INVALID_SESSION_ID|
     * @param sessionId ID of the new publish session (if successfully created).
     */
    void notifyStartPublishResponse(in int cmdId, in NanStatus status, in byte sessionId);

    /**
     * Callback invoked to notify the status of the start subscribe request from
     * |ISupplicantNanIface.startSubscribeRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.NO_RESOURCES_AVAILABLE|
     *        |NanStatusCode.INVALID_SESSION_ID|
     * @param sessionId ID of the new subscribe session (if successfully created).
     */
    void notifyStartSubscribeResponse(in int cmdId, in NanStatus status, in byte sessionId);

    /**
     * Callback invoked to notify the status of the stop publish request from
     * |ISupplicantNanIface.stopPublishRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *         |NanStatusCode.SUCCESS|
     *         |NanStatusCode.INVALID_SESSION_ID|
     *         |NanStatusCode.INTERNAL_FAILURE|
     */
    void notifyStopPublishResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked to notify the status of the stop subscribe request from
     * |ISupplicantNanIface.stopSubscribeRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *         |NanStatusCode.SUCCESS|
     *         |NanStatusCode.INVALID_SESSION_ID|
     *         |NanStatusCode.INTERNAL_FAILURE|
     */
    void notifyStopSubscribeResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to a transmit followup request
     * |ISupplicantNanIface.transmitFollowupRequest|. Indicates the response from the local
     * firmware/hardware. The result of the over-the-air transmission is reported via
     * |eventTransmitFollowup|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.INVALID_SESSION_ID|
     *        |NanStatusCode.INVALID_PEER_ID|
     *        |NanStatusCode.FOLLOWUP_TX_QUEUE_FULL|
     */
    void notifyTransmitFollowupResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to an initiate NAN pairing bootstrapping request.
     * |ISupplicantNanIface.initiateBootstrappingRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.INVALID_PEER_ID|
     * @param bootstrappingInstanceId ID of the new pairing being negotiated (on successful status).
     */
    void notifyInitiateBootstrappingResponse(
            in int cmdId, in NanStatus status, in int bootstrappingInstanceId);

    /**
     * Callback invoked in response to a respond to pairing bootstrapping indication request.
     * |ISupplicantNanIface.respondToBootstrappingIndicationRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.INVALID_NDP_ID|
     */
    void notifyRespondToBootstrappingIndicationResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to an initiate NAN pairing request
     * |ISupplicantNanIface.initiatePairingRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.INVALID_PEER_ID|
     * @param pairingInstanceId ID of the new pairing being negotiated (on successful status).
     */
    void notifyInitiatePairingResponse(in int cmdId, in NanStatus status, in int pairingInstanceId);

    /**
     * Callback invoked in response to a respond to NAN pairing indication request
     * |ISupplicantNanIface.respondToPairingIndicationRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.INVALID_NDP_ID|
     */
    void notifyRespondToPairingIndicationResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to a terminate pairing request
     * |ISupplicantNanIface.terminatePairingRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.INVALID_PAIRING_ID|
     */
    void notifyTerminatePairingResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to an initiate data path request
     * |ISupplicantNanIface.initiateDataPathRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.INVALID_PEER_ID|
     * @param ndpInstanceId ID of the new data path being negotiated (on successful status).
     */
    void notifyInitiateDataPathResponse(in int cmdId, in NanStatus status, in int ndpInstanceId);

    /**
     * Callback invoked in response to a respond to data path indication request
     * |ISupplicantNanIface.respondToDataPathIndicationRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.INVALID_NDP_ID|
     */
    void notifyRespondToDataPathIndicationResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to a terminate data path request
     * |ISupplicantNanIface.terminateDataPathRequest|.
     *
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     *        |NanStatusCode.PROTOCOL_FAILURE|
     *        |NanStatusCode.INVALID_NDP_ID|
     */
    void notifyTerminateDataPathResponse(in int cmdId, in NanStatus status);

    /**
     * Callback invoked in response to change NDL schedule request
     * |ISupplicantNanIface.setSchedule|.
     * @param cmdId Command Id corresponding to the original request.
     * @param status NanStatus of the operation. Possible status codes are:
     *        |NanStatusCode.SUCCESS|
     *        |NanStatusCode.INVALID_ARGS|
     *        |NanStatusCode.INTERNAL_FAILURE|
     */
    void notifyScheduleUpdated(in int cmdId, in NanStatus status);
}
