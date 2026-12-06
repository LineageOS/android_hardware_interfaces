//
// Copyright (C) 2022 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

//! Emulated implementation of device traits for `IRemotelyProvisionedComponent`.

use core::cell::RefCell;
use kmr_common::crypto::{ec, ec::CoseKeyPurpose, KeyMaterial};
use kmr_common::{crypto, rpc_err, vec_try, Error};
use kmr_crypto_boring::{ec::BoringEc, hmac::BoringHmac, rng::BoringRng};
use kmr_ta::device::{
    CsrSigningAlgorithm, DiceInfo, PubDiceArtifacts, RetrieveRpcArtifacts, RpcV2Req,
};
use kmr_wire::coset::{iana, CoseSign1Builder, HeaderBuilder};
use kmr_wire::keymint::{Digest, EcCurve};
use kmr_wire::{cbor::value::Value, coset::AsCborValue, rpc, CborError};

// CBOR map keys in the DiceChainEntryPayload. See generateCertificateRequestV2.cddl.
const ISSUER: i64 = 1;
const SUBJECT: i64 = 2;
const CODE_HASH: i64 = -4670545;
const CONFIG_DESC: i64 = -4670548;
const AUTHORITY_HASH: i64 = -4670549;
const MODE: i64 = -4670551;
const SUBJECT_PUBLIC_KEY: i64 = -4670552;
const KEY_USAGE: i64 = -4670553;
const PROFILE_NAME: i64 = -4670554;
const COMPONENT_NAME: i64 = -70002;
const SECURITY_VERSION: i64 = -70005;

/// Trait to encapsulate deterministic derivation of secret data.
pub trait DeriveBytes {
    /// Derive `output_len` bytes of data from `context`, deterministically.
    fn derive_bytes(&self, context: &[u8], output_len: usize) -> Result<Vec<u8>, Error>;
}

/// Common emulated implementation of RPC artifact retrieval.
///
/// This implementation is only suitable for use in non-secure environments (e.g. emulators such as
/// Cuttlefish), as it uses non-persistent key material to produce a degenerate DICE chain.
pub struct Artifacts<T: DeriveBytes> {
    derive: T,
    profile_name: Option<String>,
    sign_algo: CsrSigningAlgorithm,
    // Invariant once populated: `self.dice_info.signing_algorithm` == `self.sign_algo`
    dice_info: RefCell<Option<DiceInfo>>,
    // Invariant once populated: `self.bcc_signing_key` is a variant that matches `self.sign_algo`
    bcc_signing_key: RefCell<Option<ec::Key>>,
}

impl<T: DeriveBytes> RetrieveRpcArtifacts for Artifacts<T> {
    fn derive_bytes_from_hbk(
        &self,
        _hkdf: &dyn crypto::Hkdf,
        context: &[u8],
        output_len: usize,
    ) -> Result<Vec<u8>, Error> {
        self.derive.derive_bytes(context, output_len)
    }

    fn get_dice_info(&self, _test_mode: rpc::TestMode) -> Result<DiceInfo, Error> {
        if self.dice_info.borrow().is_none() {
            let (dice_info, priv_key) =
                self.generate_dice_artifacts(self.profile_name.clone(), rpc::TestMode(false))?;
            *self.dice_info.borrow_mut() = Some(dice_info);
            *self.bcc_signing_key.borrow_mut() = Some(priv_key);
        }

        Ok(self
            .dice_info
            .borrow()
            .as_ref()
            .ok_or_else(|| rpc_err!(Failed, "DICE artifacts are not initialized."))?
            .clone())
    }

    fn sign_data(
        &self,
        ec: &dyn crypto::Ec,
        data: &[u8],
        _rpc_v2: Option<RpcV2Req>,
    ) -> Result<Vec<u8>, Error> {
        // DICE artifacts should have been initialized via `get_dice_info()` by the time this
        // method is called.
        let private_key = self
            .bcc_signing_key
            .borrow()
            .as_ref()
            .ok_or_else(|| rpc_err!(Failed, "DICE artifacts are not initialized."))?
            .clone();

        let mut op = ec.begin_sign(private_key.into(), self.signing_digest())?;
        op.update(data)?;
        let sig = op.finish()?;
        crypto::ec::to_cose_signature(self.signing_curve(), sig)
    }
}

impl<T: DeriveBytes> Artifacts<T> {
    /// Constructor.
    pub fn new(derive: T, sign_algo: CsrSigningAlgorithm) -> Self {
        Self::new_with_profile(None, derive, sign_algo)
    }

    /// Constructor.
    pub fn new_with_profile(
        profile_name: Option<String>,
        derive: T,
        sign_algo: CsrSigningAlgorithm,
    ) -> Self {
        Self {
            derive,
            profile_name,
            sign_algo,
            dice_info: RefCell::new(None),
            bcc_signing_key: RefCell::new(None),
        }
    }

    /// Indicate the curve used in signing.
    fn signing_curve(&self) -> EcCurve {
        match self.sign_algo {
            CsrSigningAlgorithm::ES256 => EcCurve::P256,
            CsrSigningAlgorithm::ES384 => EcCurve::P384,
            CsrSigningAlgorithm::EdDSA => EcCurve::Curve25519,
        }
    }

    /// Indicate the digest used in signing.
    fn signing_digest(&self) -> Digest {
        match self.sign_algo {
            CsrSigningAlgorithm::ES256 => Digest::Sha256,
            CsrSigningAlgorithm::ES384 => Digest::Sha384,
            CsrSigningAlgorithm::EdDSA => Digest::None,
        }
    }

    /// Indicate the COSE algorithm value associated with signing.
    fn signing_cose_algo(&self) -> iana::Algorithm {
        match self.sign_algo {
            CsrSigningAlgorithm::ES256 => iana::Algorithm::ES256,
            CsrSigningAlgorithm::ES384 => iana::Algorithm::ES384,
            CsrSigningAlgorithm::EdDSA => iana::Algorithm::EdDSA,
        }
    }

    /// Indicate the curve type associated with signing.
    fn signing_curve_type(&self) -> crypto::CurveType {
        match self.sign_algo {
            CsrSigningAlgorithm::ES256 | CsrSigningAlgorithm::ES384 => crypto::CurveType::Nist,
            CsrSigningAlgorithm::EdDSA => crypto::CurveType::EdDsa,
        }
    }

    /// Generate DICE key.
    fn generate_dice_key(&self, context: &[u8], ec: &dyn crypto::Ec) -> Result<ec::Key, Error> {
        match self.sign_algo {
            CsrSigningAlgorithm::EdDSA => {
                let secret = self.derive_bytes_from_hbk(&BoringHmac, context, 32)?;
                let key_material = ec::import_raw_ed25519_key(&secret)?;
                match key_material {
                    KeyMaterial::Ec(_, _, crypto::OpaqueOr::Explicit(key)) => Ok(key),
                    _ => Err(rpc_err!(Failed, "expected explicit Ec key")),
                }
            }
            // TODO(b/450960806): Implement deterministic scalar derivation via HKDF extra bits
            // and modular reduction so ES256/ES384 DICE chains persist across reboots.
            CsrSigningAlgorithm::ES256 => {
                let key_material = ec.generate_nist_key(&mut BoringRng, ec::NistCurve::P256, &[])?;
                match key_material {
                    KeyMaterial::Ec(_, _, crypto::OpaqueOr::Explicit(key)) => Ok(key),
                    _ => Err(rpc_err!(Failed, "expected explicit Ec key")),
                }
            }
            CsrSigningAlgorithm::ES384 => {
                let key_material = ec.generate_nist_key(&mut BoringRng, ec::NistCurve::P384, &[])?;
                match key_material {
                    KeyMaterial::Ec(_, _, crypto::OpaqueOr::Explicit(key)) => Ok(key),
                    _ => Err(rpc_err!(Failed, "expected explicit Ec key")),
                }
            }
        }
    }

    fn create_dice_cert(
        &self,
        ec: &dyn crypto::Ec,
        issuer_key: &ec::Key,
        subject_key: &ec::Key,
        issuer_name: &str,
        subject_name: &str,
        profile: Option<String>,
    ) -> Result<Value, Error> {
        let curve = self.signing_curve();
        let curve_type = self.signing_curve_type();
        let iana_algo = self.signing_cose_algo();

        let pub_cose_key = crypto::OpaqueOr::Explicit(subject_key.clone()).public_cose_key(
            ec,
            curve,
            curve_type,
            CoseKeyPurpose::Sign,
            None,
            rpc::TestMode(false),
        )?;

        let cose_key_cbor = pub_cose_key.to_cbor_value().map_err(CborError::from)?;
        let cose_key_cbor_data = kmr_ta::rkp::serialize_cbor(&cose_key_cbor)?;

        let mut config_desc_map = Vec::new();
        config_desc_map.try_reserve(2).map_err(|_e| CborError::AllocationFailed)?;
        config_desc_map.push((Value::Integer(COMPONENT_NAME.into()), Value::Text(String::from(subject_name))));
        config_desc_map.push((Value::Integer(SECURITY_VERSION.into()), Value::Integer(1.into())));
        let config_desc_data = kmr_ta::rkp::serialize_cbor(&Value::Map(config_desc_map))?;

        let mut contents = Vec::new();
        let contents_count = if profile.is_some() { 9 } else { 8 };
        contents.try_reserve(contents_count).map_err(|_e| CborError::AllocationFailed)?;
        contents.push((Value::Integer(ISSUER.into()), Value::Text(String::from(issuer_name))));
        contents.push((Value::Integer(SUBJECT.into()), Value::Text(String::from(subject_name))));
        contents.push((Value::Integer(SUBJECT_PUBLIC_KEY.into()), Value::Bytes(cose_key_cbor_data)));
        // Key Usage field contains a CBOR byte string of the bits which correspond
        // to `keyCertSign` as per RFC 5280 Section 4.2.1.3 (in little-endian byte order)
        contents.push((Value::Integer(KEY_USAGE.into()), Value::Bytes(vec_try![0x20]?)));
        contents.push((Value::Integer(MODE.into()), Value::Bytes(vec_try![1]?)));
        contents.push((Value::Integer(CODE_HASH.into()), Value::Bytes(vec_try![0u8; 64]?)));
        contents.push((Value::Integer(CONFIG_DESC.into()), Value::Bytes(config_desc_data)));
        contents.push((Value::Integer(AUTHORITY_HASH.into()), Value::Bytes(vec_try![0u8; 64]?)));
        if let Some(profile) = profile {
            contents.push((Value::Integer(PROFILE_NAME.into()), Value::Text(profile)));
        }
        let dice_chain_entry_payload = Value::Map(contents);
        let dice_chain_entry_payload_data = kmr_ta::rkp::serialize_cbor(&dice_chain_entry_payload)?;

        let protected = HeaderBuilder::new().algorithm(iana_algo).build();
        let digest = self.signing_digest();
        let dice_chain_entry = CoseSign1Builder::new()
            .protected(protected)
            .payload(dice_chain_entry_payload_data)
            .try_create_signature(&[], |input| {
                let mut op = ec.begin_sign(crypto::OpaqueOr::Explicit(issuer_key.clone()), digest)?;
                op.update(input)?;
                let sig = op.finish()?;
                crypto::ec::to_cose_signature(curve, sig)
            })?
            .build();

        Ok(dice_chain_entry.to_cbor_value().map_err(CborError::from)?)
    }

    fn generate_dice_artifacts(
        &self,
        profile: Option<String>,
        _test_mode: rpc::TestMode,
    ) -> Result<(DiceInfo, ec::Key), Error> {
        let ec = BoringEc::default();

        let uds_key = self.generate_dice_key(b"UDS Seed", &ec)?;
        let stage1_key = self.generate_dice_key(b"Stage 1 Seed", &ec)?;
        let stage2_key = self.generate_dice_key(b"Stage 2 Seed", &ec)?;

        let curve = self.signing_curve();
        let curve_type = self.signing_curve_type();

        let uds_pub_cose_key = crypto::OpaqueOr::Explicit(uds_key.clone()).public_cose_key(
            &ec,
            curve,
            curve_type,
            CoseKeyPurpose::Sign,
            None, /* no key ID */
            rpc::TestMode(false),
        )?;
        let uds_cose_key_cbor = uds_pub_cose_key.to_cbor_value().map_err(CborError::from)?;

        let cert1 = self.create_dice_cert(&ec, &uds_key, &stage1_key, "UDS", "Stage 1", profile.clone())?;
        let cert2 = self.create_dice_cert(&ec, &stage1_key, &stage2_key, "Stage 1", "Stage 2 (KeyMint)", profile)?;

        // Construct `DiceCertChain`
        let dice_cert_chain = Value::Array(vec_try![uds_cose_key_cbor, cert1, cert2]?);
        let dice_cert_chain_data = kmr_ta::rkp::serialize_cbor(&dice_cert_chain)?;

        // Construct `UdsCerts` as an empty CBOR map
        let uds_certs_data = kmr_ta::rkp::serialize_cbor(&Value::Map(Vec::new()))?;

        let pub_dice_artifacts =
            PubDiceArtifacts { dice_cert_chain: dice_cert_chain_data, uds_certs: uds_certs_data };

        let dice_info = DiceInfo {
            pub_dice_artifacts,
            signing_algorithm: self.sign_algo,
            rpc_v2_test_cdi_priv: None,
        };

        Ok((dice_info, stage2_key))
    }
}
