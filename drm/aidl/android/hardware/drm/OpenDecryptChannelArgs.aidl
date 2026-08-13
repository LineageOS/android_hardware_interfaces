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

import android.hardware.drm.Mode;

/**
 * Arguments required to authorize and mint a direct data-plane decryption channel.
 * Passed from the ICryptoPlugin client to IDecryptFactory during channel creation.
 */
@VintfStability
parcelable OpenDecryptChannelArgs {
    /**
     * Opaque DRM session ID authorizing this channel.
     *
     * Provenance: Created during session initialization via ICryptoPlugin::openSession or
     * IDecryptFactory::openSession.
     *
     * Usage: Used by IDecryptFactory::getDecryptChannel to verify session validity, check key
     * authorization, and associate the minted IDecrypt channel with active license keys.
     */
    byte[] sessionId;
    /** Content key ID to which this IDecrypt instance is permanently bound for its entire lifetime. */
    byte[] keyId;
    /** (Optional Hint) True if output will be written to secure memory (L1). Authoritative secure flag is provided per-frame in DecryptArgs. */
    boolean secure;
    /** (Optional Hint) Default cipher mode (AES_CTR / AES_CBC) for hardware accelerator warmup. Authoritative mode is provided per-frame in DecryptArgs. */
    Mode defaultMode;
}
