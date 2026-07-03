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

import android.hardware.wifi.supplicant.ISupplicantNanIfaceEventCallback;
import android.hardware.wifi.supplicant.NanBootstrappingRequest;
import android.hardware.wifi.supplicant.NanBootstrappingResponse;
import android.hardware.wifi.supplicant.NanConfigRequest;
import android.hardware.wifi.supplicant.NanEnableRequest;
import android.hardware.wifi.supplicant.NanInitiateDataPathRequest;
import android.hardware.wifi.supplicant.NanPairingRequest;
import android.hardware.wifi.supplicant.NanPublishRequest;
import android.hardware.wifi.supplicant.NanRespondToDataPathIndicationRequest;
import android.hardware.wifi.supplicant.NanRespondToPairingIndicationRequest;
import android.hardware.wifi.supplicant.NanSchedule;
import android.hardware.wifi.supplicant.NanSubscribeRequest;
import android.hardware.wifi.supplicant.NanTerminateDataPathRequest;
import android.hardware.wifi.supplicant.NanTransmitFollowupRequest;

/**
 * Interface used to represent a single NAN (Neighbour Aware Network) iface.
 *
 * References to "NAN Spec" are to the Wi-Fi Alliance "Wi-Fi Neighbor Awareness Networking (NAN)
 * Technical Specification".
 */
@VintfStability
interface ISupplicantNanIface {
    /**
     * Requests notifications of significant events on this iface. Multiple calls to this must
     * register multiple callbacks, each of which must receive all events.
     *
     * @param callback An instance of the |ISupplicantNanIfaceEventCallback| AIDL interface
     *        object.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|
     */
    void registerEventCallback(in ISupplicantNanIfaceEventCallback callback);

    /**
     * Get NAN capabilities. Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyCapabilitiesResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void getCapabilitiesRequest(in int cmdId);

    /**
     * Configures and activates NAN clustering (does not start a discovery session or set up
     * data-interfaces or data-paths). Uses the |ISupplicantNanIface.configureRequest| method to
     * change the configuration of an already enabled NAN interface.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyEnableResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg1 Instance of |NanEnableRequest|.
     * @param msg2 Instance of |NanConfigRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_UNSUPPORTED|,
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void enableRequest(in int cmdId, in NanEnableRequest msg1, in NanConfigRequest msg2);

    /**
     * Configures an existing NAN functionality (i.e. assumes |ISupplicantNanIface.enableRequest|
     * already submitted and succeeded). Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyConfigResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanConfigRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_UNSUPPORTED|,
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void configRequest(in int cmdId, in NanConfigRequest msg);

    /**
     * Disables NAN functionality.
     * Asynchronous response is with |ISupplicantNanIfaceEventCallback.notifyDisableResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void disableRequest(in int cmdId);

    /**
     * Creates a NAN Data Interface.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyCreateDataInterfaceResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param ifaceName The name of the interface, e.g. "aware0".
     * @param MacAddr The MAC address of the interface
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void createDataInterfaceRequest(in int cmdId, in String ifaceName, in byte[6] MacAddr);

    /**
     * Deletes a NAN Data Interface.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyDeleteDataInterfaceResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param ifaceName The name of the interface, e.g. "aware0".
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void deleteDataInterfaceRequest(in int cmdId, in String ifaceName);

    /**
     * Publish request to start advertising a discovery service.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyStartPublishResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanPublishRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void startPublishRequest(in int cmdId, in NanPublishRequest msg);

    /**
     * Subscribe request to start searching for a discovery service.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyStartSubscribeResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanSubscribeRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void startSubscribeRequest(in int cmdId, in NanSubscribeRequest msg);

    /**
     * Stop publishing a discovery service.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyStopPublishResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param sessionId ID of the publish discovery session to be stopped.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void stopPublishRequest(in int cmdId, in byte sessionId);

    /**
     * Stop subscribing to a discovery service.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyStopSubscribeResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param sessionId ID of the subscribe discovery session to be stopped.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void stopSubscribeRequest(in int cmdId, in byte sessionId);

    /**
     * NAN transmit follow up message request.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyTransmitFollowupResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanTransmitFollowupRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void transmitFollowupRequest(in int cmdId, in NanTransmitFollowupRequest msg);

    /**
     * Initiate a NAN pairing bootstrapping operation: Initiator.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyInitiateBootstrappingResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanBootstrappingRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void initiateBootstrappingRequest(in int cmdId, in NanBootstrappingRequest msg);

    /**
     * Respond to a received request indication of NAN pairing bootstrapping operation.
     * An indication is received by the Responder from the Initiator.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyRespondToPairingIndicationResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanBootstrappingResponse|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void respondToBootstrappingIndicationRequest(in int cmdId, in NanBootstrappingResponse msg);

    /**
     * Initiate a NAN pairing operation: Initiator.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyInitiatePairingResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanPairingRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void initiatePairingRequest(in int cmdId, in NanPairingRequest msg);

    /**
     * Respond to a received request indication of NAN pairing setup operation.
     * An indication is received by the Responder from the Initiator.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyRespondToPairingIndicationResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanRespondToPairingIndicationRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void respondToPairingIndicationRequest(
            in int cmdId, in NanRespondToPairingIndicationRequest msg);

    /**
     * Aware pairing termination request. Executed by either the Initiator
     * or Responder.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyTerminatePairingResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param pairingInstanceId Pairing instance ID to be terminated.
     * @param peerDiscMacAddr MAC address of the peer. This is the MAC address of the peer's
     *        management/discovery NAN interface.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void terminatePairingRequest(
            in int cmdId, in int pairingInstanceId, in byte[6] peerDiscMacAddr);

    /**
     * Initiate a data-path (NDP) setup operation: Initiator.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyInitiateDataPathResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanInitiateDataPathRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void initiateDataPathRequest(in int cmdId, in NanInitiateDataPathRequest msg);

    /**
     * Respond to a received data indication as part of a data-path (NDP) setup operation.
     * An indication is received by the Responder from the Initiator.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyRespondToDataPathIndicationResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanRespondToDataPathIndicationRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void respondToDataPathIndicationRequest(
            in int cmdId, in NanRespondToDataPathIndicationRequest msg);

    /**
     * Data-path (NDP) termination request. Executed by either Initiator or Responder.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyTerminateDataPathResponse|.
     *
     * @param cmdId Command Id to use for this invocation.
     * @param msg Instance of |NanTerminateDataPathRequest|.
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_IFACE_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|
     */
    void terminateDataPathRequest(in int cmdId, in NanTerminateDataPathRequest msg);

    /**
     * Set local NDL schedule.
     * Asynchronous response is with
     * |ISupplicantNanIfaceEventCallback.notifyScheduleUpdated|.

     * @param cmdId Command Id to use for this invocation.
     * @param schedule Local NDL schedule
     * @throws ServiceSpecificException with one of the following values:
     *         |SupplicantStatusCode.FAILURE_ARGS_INVALID|,
     *         |SupplicantStatusCode.FAILURE_UNKNOWN|

     */
    void setSchedule(in int cmdId, in NanSchedule[] schedule);
}
