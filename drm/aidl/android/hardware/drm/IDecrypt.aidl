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

import android.hardware.drm.DecryptArgs;
import android.hardware.drm.SharedBuffer;

/**
 * Direct data-plane decryption channel for an authorized DRM session.
 * Bypasses the CDM process for high-frequency frame processing.
 * Notice: Each IDecrypt instance is permanently bound to a single keyId for its lifetime.
 *
 * VTS Test Expectations:
 * - Implementations MUST reject decrypt() invocations where args.keyId differs from the bound lifetime keyId.
 * - Implementations MUST reject decrypt() invocations referencing an unregistered bufferId or out-of-bounds offset/size.
 * - In rejection scenarios, decrypt() MUST return a clean VINTF error status (e.g., ERROR_DRM_CANNOT_HANDLE or BAD_VALUE)
 *   without attempting unauthorized hardware memory access or crashing.
 */
@VintfStability
interface IDecrypt {
    /**
     * Registers a shared memory heap for subsequent decrypt source/destination buffers.
     *
     * @param base SharedBuffer containing sequence bufferId, size, and NativeHandle fd.
     * @throws ServiceSpecificException with Status::BAD_VALUE if buffer handle or size is invalid.
     */
    void setSharedBufferBase(in SharedBuffer base);

    /**
     * Decrypts a video/audio frame using the authorized session keys.
     *
     * @param args Decrypt arguments (keyId, iv, subsamples, source/dest bufferIds).
     * @return Number of bytes decrypted on success.
     * @throws ServiceSpecificException with Status::ERROR_DRM_CANNOT_HANDLE if keyId or algorithm is unsupported,
     *         Status::BAD_VALUE if bufferId or offset/size is invalid,
     *         or Status::ERROR_DRM_SESSION_NOT_OPENED if the session is closed or invalid.
     */
    int decrypt(in DecryptArgs args);
}
