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

package android.hardware.drm;

import android.hardware.drm.IDecrypt;
import android.hardware.drm.OpenDecryptChannelArgs;

/**
 * Open-source AOSP factory interface implemented by vendor data-plane bypass services (e.g., OPK).
 * Invoked by ICryptoPlugin (CDM process) during session initialization to mint data-plane channels.
 *
 * VTS Test Expectations:
 * - Implementations MUST return a valid, non-null IDecrypt binder token for an authorized sessionId and keyId.
 * - Implementations MUST reject invocations with a bogus, expired, or unauthorized sessionId by throwing
 *   a clean VINTF service-specific error status (e.g., ERROR_DRM_SESSION_NOT_OPENED).
 */
@VintfStability
interface IDecryptFactory {
    /**
     * Mints a direct data-plane decryption channel (IDecrypt) bound to a specific session and keyId.
     *
     * @param args Session ID, key ID, and optional pipeline hints.
     * @return IDecrypt binder token on success.
     * @throws ServiceSpecificException with Status::ERROR_DRM_DECRYPT_UNIT_NOT_INITIALIZED
     *         if called before initialize() or after terminate().
     * @throws ServiceSpecificException with Status::ERROR_DRM_SESSION_NOT_OPENED
     *         if args.sessionId is invalid or closed.
     * @throws ServiceSpecificException with Status::BAD_VALUE if args.keyId is malformed.
     */
    IDecrypt getDecryptChannel(in OpenDecryptChannelArgs args);

    /**
     * Initializes the underlying vendor DRM hardware or TEE subsystem for testing and operational session creation.
     */
    void initialize();

    /**
     * Terminates the underlying vendor DRM hardware subsystem and releases any active test sessions or resources.
     * Calling terminate() invalidates existing session handles and IDecrypt channel instances.
     * Subsequent calls to getDecryptChannel() or openSession() will fail until initialize() is called again.
     */
    void terminate();

    /**
     * Opens a new DRM session handle for testing channel creation and decryption workflows.
     *
     * @return Opaque byte array representing the newly opened session ID on success.
     * @throws ServiceSpecificException with Status::ERROR_DRM_DECRYPT_UNIT_NOT_INITIALIZED
     *         if called before initialize() or after terminate().
     */
    byte[] openSession();

    /**
     * Closes an active DRM session associated with the specified session handle.
     *
     * @param sessionId Opaque byte array representing the active session ID to close.
     * @throws ServiceSpecificException with Status::ERROR_DRM_SESSION_NOT_OPENED
     *         if sessionId is invalid or already closed.
     */
    void closeSession(in byte[] sessionId);
}
