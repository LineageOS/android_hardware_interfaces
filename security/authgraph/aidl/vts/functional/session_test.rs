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

use android_hardware_security_authgraph::aidl::android::hardware::security::authgraph::{
    IAuthGraphKeyExchange::IAuthGraphKeyExchange, Identity::Identity,
};
use binder::Strong;
use rdroidtest::rdroidtest;

const INTERFACE_NAME: &str = "android.hardware.security.authgraph.IAuthGraphKeyExchange";

fn get_instances() -> Vec<(String, String)> {
    binder::get_declared_instances(INTERFACE_NAME)
        .unwrap_or_default()
        .into_iter()
        .map(|s| (s.clone(), s))
        .collect()
}

/// Check that the signature in the encoded COSE_Sign1 data is correct,
/// and that the payload matches.
fn check_signature(_pub_cose_key: &[u8], _payload: &[u8], _signature: &[u8]) {
    // TODO: implement me
}

fn signing_key_from_identity(identity: &Identity) -> &[u8] {
    // TODO: This is a CBOR-encoded `Identity` which currently happens to be a COSE_Key with the
    // pubkey This will change in future.
    &identity.identity
}

#[rdroidtest(get_instances())]
fn test_mainline(instance: String) -> Result<(), String> {
    let name = format!("{}/{}", INTERFACE_NAME, instance);
    let auth_node: Strong<dyn IAuthGraphKeyExchange> = binder::wait_for_interface(&name)
        .map_err(|e| format!("Failed to get binder interface: {:?}", e))?;

    let source = &auth_node;
    let sink = &auth_node;

    // Step 1: create an ephemeral ECDH key at the source.
    let source_init_info = source
        .create()
        .map_err(|e| format!("Failed to call create(): {:?}", e))?;
    let source_pub_key = source_init_info
        .key
        .pubKey
        .as_ref()
        .ok_or("source public key is missing")?;
    let _source_arc = source_init_info
        .key
        .arcFromPBK
        .as_ref()
        .ok_or("source arc from PBK is missing")?;

    // Step 2: pass the source's ECDH public key and other session info to the sink.
    let init_result = sink
        .init(
            source_pub_key,
            &source_init_info.identity,
            &source_init_info.nonce,
            source_init_info.version,
        )
        .map_err(|e| format!("Failed to call init(): {:?}", e))?;

    let sink_init_info = &init_result.sessionInitiationInfo;
    let sink_pub_key = sink_init_info
        .key
        .pubKey
        .as_ref()
        .ok_or("sink public key is missing")?;

    let sink_info = &init_result.sessionInfo;
    if sink_info.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from init(), got {}",
            sink_info.sharedKeys.len()
        ));
    }
    if sink_info.sessionId.is_empty() {
        return Err("Expect non-empty session ID from sink".into());
    }

    let sink_signing_key = signing_key_from_identity(&sink_init_info.identity);
    check_signature(
        sink_signing_key,
        &sink_info.sessionId,
        &sink_info.signature.signature,
    );

    // Step 3: pass the sink's ECDH public key and other session info to the source, so it can
    // calculate the same pair of symmetric keys.
    let source_info = source
        .finish(
            sink_pub_key,
            &sink_init_info.identity,
            &sink_info.signature,
            &sink_init_info.nonce,
            sink_init_info.version,
            &source_init_info.key,
        )
        .map_err(|e| format!("Failed to call finish(): {:?}", e))?;

    if source_info.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from finish(), got {}",
            source_info.sharedKeys.len()
        ));
    }
    if source_info.sessionId.is_empty() {
        return Err("Expect non-empty session ID from source".into());
    }

    let source_signing_key = signing_key_from_identity(&source_init_info.identity);
    check_signature(
        source_signing_key,
        &source_info.sessionId,
        &source_info.signature.signature,
    );

    // Both ends should agree on the session ID.
    if source_info.sessionId != sink_info.sessionId {
        return Err(format!(
            "session ID mismatch between source and sink: source={:?}, sink={:?}",
            source_info.sessionId, sink_info.sessionId
        ));
    }

    // Step 4: pass the source's session ID info back to the sink, so it can check it and
    // update the symmetric keys so they're marked as authentication complete.
    let auth_complete_result = sink
        .authenticationComplete(&source_info.signature, &sink_info.sharedKeys)
        .map_err(|e| format!("Failed to call authenticationComplete(): {:?}", e))?;

    if auth_complete_result.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from authComplete(), got {}",
            auth_complete_result.len()
        ));
    }
    Ok(())
}

#[rdroidtest(get_instances())]
fn test_parallel_sink(instance: String) -> Result<(), String> {
    let name = format!("{}/{}", INTERFACE_NAME, instance);
    let auth_node: Strong<dyn IAuthGraphKeyExchange> = binder::wait_for_interface(&name)
        .map_err(|e| format!("Failed to get binder interface: {:?}", e))?;

    let source = &auth_node;
    let sink1 = &auth_node;
    let sink2 = &auth_node;

    // Step 1: create ephemeral ECDH keys at the source.
    let source_init1_info = source
        .create()
        .map_err(|e| format!("Failed to call create(): {:?}", e))?;
    let source_pub_key1 = source_init1_info
        .key
        .pubKey
        .as_ref()
        .ok_or("source 1 public key is missing")?;
    let _source_arc1 = source_init1_info
        .key
        .arcFromPBK
        .as_ref()
        .ok_or("source 1 arc from PBK is missing")?;

    let source_init2_info = source
        .create()
        .map_err(|e| format!("Failed to call create(): {:?}", e))?;
    let source_pub_key2 = source_init2_info
        .key
        .pubKey
        .as_ref()
        .ok_or("source 2 public key is missing")?;
    let _source_arc2 = source_init2_info
        .key
        .arcFromPBK
        .as_ref()
        .ok_or("source 2 arc from PBK is missing")?;

    // Step 2: pass the source's ECDH public keys and other session info to the sinks.
    let init1_result = sink1
        .init(
            source_pub_key1,
            &source_init1_info.identity,
            &source_init1_info.nonce,
            source_init1_info.version,
        )
        .map_err(|e| format!("Failed to call init(): {:?}", e))?;
    let sink1_init_info = &init1_result.sessionInitiationInfo;
    let sink_pub_key1 = sink1_init_info
        .key
        .pubKey
        .as_ref()
        .ok_or("sink 1 public key is missing")?;

    let sink1_info = &init1_result.sessionInfo;
    if sink1_info.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from init(), got {}",
            sink1_info.sharedKeys.len()
        ));
    }
    if sink1_info.sessionId.is_empty() {
        return Err("Expect non-empty session ID from sink".into());
    }
    let sink1_signing_key = signing_key_from_identity(&sink1_init_info.identity);
    check_signature(
        sink1_signing_key,
        &sink1_info.sessionId,
        &sink1_info.signature.signature,
    );

    let init2_result = sink2
        .init(
            source_pub_key2,
            &source_init2_info.identity,
            &source_init2_info.nonce,
            source_init2_info.version,
        )
        .map_err(|e| format!("Failed to call init(): {:?}", e))?;
    let sink2_init_info = &init2_result.sessionInitiationInfo;
    let sink_pub_key2 = sink2_init_info
        .key
        .pubKey
        .as_ref()
        .ok_or("sink 2 public key is missing")?;

    let sink2_info = &init2_result.sessionInfo;
    if sink2_info.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from init(), got {}",
            sink2_info.sharedKeys.len()
        ));
    }
    if sink2_info.sessionId.is_empty() {
        return Err("Expect non-empty session ID from sink".into());
    }
    let sink2_signing_key = signing_key_from_identity(&sink2_init_info.identity);
    check_signature(
        sink2_signing_key,
        &sink2_info.sessionId,
        &sink2_info.signature.signature,
    );

    // Step 3: pass each sink's ECDH public key and other session info to the source, so it can
    // calculate the same pair of symmetric keys.
    let source_info1 = source
        .finish(
            sink_pub_key1,
            &sink1_init_info.identity,
            &sink1_info.signature,
            &sink1_init_info.nonce,
            sink1_init_info.version,
            &source_init1_info.key,
        )
        .map_err(|e| format!("Failed to call finish(): {:?}", e))?;
    if source_info1.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from finish(), got {}",
            source_info1.sharedKeys.len()
        ));
    }
    if source_info1.sessionId.is_empty() {
        return Err("Expect non-empty session ID from source".into());
    }
    let source_signing_key1 = signing_key_from_identity(&source_init1_info.identity);
    check_signature(
        source_signing_key1,
        &source_info1.sessionId,
        &source_info1.signature.signature,
    );

    let source_info2 = source
        .finish(
            sink_pub_key2,
            &sink2_init_info.identity,
            &sink2_info.signature,
            &sink2_init_info.nonce,
            sink2_init_info.version,
            &source_init2_info.key,
        )
        .map_err(|e| format!("Failed to call finish(): {:?}", e))?;
    if source_info2.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from finish(), got {}",
            source_info2.sharedKeys.len()
        ));
    }
    if source_info2.sessionId.is_empty() {
        return Err("Expect non-empty session ID from source".into());
    }
    let source_signing_key2 = signing_key_from_identity(&source_init2_info.identity);
    check_signature(
        source_signing_key2,
        &source_info2.sessionId,
        &source_info2.signature.signature,
    );

    // Both ends should agree on the session ID.
    if source_info1.sessionId != sink1_info.sessionId {
        return Err(format!(
            "session ID mismatch between source and sink 1: source={:?}, sink={:?}",
            source_info1.sessionId, sink1_info.sessionId
        ));
    }
    if source_info2.sessionId != sink2_info.sessionId {
        return Err(format!(
            "session ID mismatch between source and sink 2: source={:?}, sink={:?}",
            source_info2.sessionId, sink2_info.sessionId
        ));
    }

    // Step 4: pass the source's session ID info back to the sink, so it can check it and
    // update the symmetric keys so they're marked as authentication complete.
    let auth_complete_result1 = sink1
        .authenticationComplete(&source_info1.signature, &sink1_info.sharedKeys)
        .map_err(|e| format!("Failed to call authenticationComplete(): {:?}", e))?;
    if auth_complete_result1.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from authComplete(), got {}",
            auth_complete_result1.len()
        ));
    }

    let auth_complete_result2 = sink2
        .authenticationComplete(&source_info2.signature, &sink2_info.sharedKeys)
        .map_err(|e| format!("Failed to call authenticationComplete(): {:?}", e))?;
    if auth_complete_result2.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from authComplete(), got {}",
            auth_complete_result2.len()
        ));
    }

    Ok(())
}

#[rdroidtest(get_instances())]
fn test_parallel_source(instance: String) -> Result<(), String> {
    let name = format!("{}/{}", INTERFACE_NAME, instance);
    let auth_node: Strong<dyn IAuthGraphKeyExchange> = binder::wait_for_interface(&name)
        .map_err(|e| format!("Failed to get binder interface: {:?}", e))?;

    let source1 = &auth_node;
    let source2 = &auth_node;
    let sink = &auth_node;

    // Step 1: create an ephemeral ECDH key at each of the sources.
    let source1_init_info = source1
        .create()
        .map_err(|e| format!("Failed to call create(): {:?}", e))?;
    let source_pub_key1 = source1_init_info
        .key
        .pubKey
        .as_ref()
        .ok_or("source 1 public key is missing")?;
    let _source_arc1 = source1_init_info
        .key
        .arcFromPBK
        .as_ref()
        .ok_or("source 1 arc from PBK is missing")?;

    let source2_init_info = source2
        .create()
        .map_err(|e| format!("Failed to call create(): {:?}", e))?;
    let source_pub_key2 = source2_init_info
        .key
        .pubKey
        .as_ref()
        .ok_or("source 2 public key is missing")?;
    let _source_arc2 = source2_init_info
        .key
        .arcFromPBK
        .as_ref()
        .ok_or("source 2 arc from PBK is missing")?;

    // Step 2: pass each source's ECDH public key and other session info to the sink.
    let init1_result = sink
        .init(
            source_pub_key1,
            &source1_init_info.identity,
            &source1_init_info.nonce,
            source1_init_info.version,
        )
        .map_err(|e| format!("Failed to call init(): {:?}", e))?;
    let sink_init1_info = &init1_result.sessionInitiationInfo;
    let sink_pub_key1 = sink_init1_info
        .key
        .pubKey
        .as_ref()
        .ok_or("sink 1 public key is missing")?;

    let sink_info1 = &init1_result.sessionInfo;
    if sink_info1.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from init(), got {}",
            sink_info1.sharedKeys.len()
        ));
    }
    if sink_info1.sessionId.is_empty() {
        return Err("Expect non-empty session ID from sink".into());
    }
    let sink_signing_key1 = signing_key_from_identity(&sink_init1_info.identity);
    check_signature(
        sink_signing_key1,
        &sink_info1.sessionId,
        &sink_info1.signature.signature,
    );

    let init2_result = sink
        .init(
            source_pub_key2,
            &source2_init_info.identity,
            &source2_init_info.nonce,
            source2_init_info.version,
        )
        .map_err(|e| format!("Failed to call init(): {:?}", e))?;
    let sink_init2_info = &init2_result.sessionInitiationInfo;
    let sink_pub_key2 = sink_init2_info
        .key
        .pubKey
        .as_ref()
        .ok_or("sink 2 public key is missing")?;

    let sink_info2 = &init2_result.sessionInfo;
    if sink_info2.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from init(), got {}",
            sink_info2.sharedKeys.len()
        ));
    }
    if sink_info2.sessionId.is_empty() {
        return Err("Expect non-empty session ID from sink".into());
    }
    let sink_signing_key2 = signing_key_from_identity(&sink_init2_info.identity);
    check_signature(
        sink_signing_key2,
        &sink_info2.sessionId,
        &sink_info2.signature.signature,
    );

    // Step 3: pass the sink's ECDH public keys and other session info to the each of the sources.
    let source1_info = source1
        .finish(
            sink_pub_key1,
            &sink_init1_info.identity,
            &sink_info1.signature,
            &sink_init1_info.nonce,
            sink_init1_info.version,
            &source1_init_info.key,
        )
        .map_err(|e| format!("Failed to call finish(): {:?}", e))?;
    if source1_info.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from finish(), got {}",
            source1_info.sharedKeys.len()
        ));
    }
    if source1_info.sessionId.is_empty() {
        return Err("Expect non-empty session ID from source".into());
    }
    let source1_signing_key = signing_key_from_identity(&source1_init_info.identity);
    check_signature(
        source1_signing_key,
        &source1_info.sessionId,
        &source1_info.signature.signature,
    );

    let source2_info = source2
        .finish(
            sink_pub_key2,
            &sink_init2_info.identity,
            &sink_info2.signature,
            &sink_init2_info.nonce,
            sink_init2_info.version,
            &source2_init_info.key,
        )
        .map_err(|e| format!("Failed to call finish(): {:?}", e))?;
    if source2_info.sharedKeys.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from finish(), got {}",
            source2_info.sharedKeys.len()
        ));
    }
    if source2_info.sessionId.is_empty() {
        return Err("Expect non-empty session ID from source".into());
    }
    let source2_signing_key = signing_key_from_identity(&source2_init_info.identity);
    check_signature(
        source2_signing_key,
        &source2_info.sessionId,
        &source2_info.signature.signature,
    );

    // Both ends should agree on the session ID.
    if source1_info.sessionId != sink_info1.sessionId {
        return Err(format!(
            "session ID mismatch between source 1 and sink: source={:?}, sink={:?}",
            source1_info.sessionId, sink_info1.sessionId
        ));
    }
    if source2_info.sessionId != sink_info2.sessionId {
        return Err(format!(
            "session ID mismatch between source 2 and sink: source={:?}, sink={:?}",
            source2_info.sessionId, sink_info2.sessionId
        ));
    }

    // Step 4: pass the each source's session ID info back to the sink, so it can check it and
    // update the symmetric keys so they're marked as authentication complete.
    let auth_complete_result1 = sink
        .authenticationComplete(&source1_info.signature, &sink_info1.sharedKeys)
        .map_err(|e| format!("Failed to call authenticationComplete(): {:?}", e))?;
    if auth_complete_result1.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from authComplete(), got {}",
            auth_complete_result1.len()
        ));
    }

    let auth_complete_result2 = sink
        .authenticationComplete(&source2_info.signature, &sink_info2.sharedKeys)
        .map_err(|e| format!("Failed to call authenticationComplete(): {:?}", e))?;
    if auth_complete_result2.len() != 2 {
        return Err(format!(
            "Expect two symmetric keys from authComplete(), got {}",
            auth_complete_result2.len()
        ));
    }

    Ok(())
}

#[rdroidtest(get_instances())]
fn test_fresh_nonces(instance: String) -> Result<(), String> {
    let name = format!("{}/{}", INTERFACE_NAME, instance);
    let auth_node: Strong<dyn IAuthGraphKeyExchange> = binder::wait_for_interface(&name)
        .map_err(|e| format!("Failed to get binder interface: {:?}", e))?;

    let source = &auth_node;
    let sink = &auth_node;

    let source_init_info1 = source
        .create()
        .map_err(|e| format!("Failed to call create(): {:?}", e))?;
    let source_init_info2 = source
        .create()
        .map_err(|e| format!("Failed to call create(): {:?}", e))?;

    // Two calls to create() should result in the same identity but different nonce values.
    if source_init_info1.identity != source_init_info2.identity {
        return Err(format!(
            "identities mismatch between two create() calls: source1={:?}, source2={:?}",
            source_init_info1.identity, source_init_info2.identity
        ));
    }
    if source_init_info1.nonce == source_init_info2.nonce {
        return Err(format!(
            "nonces match between two create() calls, both are {:?}",
            source_init_info1.nonce
        ));
    }
    if source_init_info1.key.pubKey == source_init_info2.key.pubKey {
        return Err(format!(
            "public keys match between two create() calls, both are {:?}",
            source_init_info1.key.pubKey
        ));
    }
    if source_init_info1.key.arcFromPBK == source_init_info2.key.arcFromPBK {
        return Err(format!(
            "arcs from PBK match between two create() calls, both are {:?}",
            source_init_info1.key.arcFromPBK
        ));
    }

    let source_pub_key1 = source_init_info1
        .key
        .pubKey
        .as_ref()
        .ok_or("source 1 public key is missing")?;
    let source_pub_key2 = source_init_info2
        .key
        .pubKey
        .as_ref()
        .ok_or("source 2 public key is missing")?;

    let init_result1 = sink
        .init(
            source_pub_key1,
            &source_init_info1.identity,
            &source_init_info1.nonce,
            source_init_info1.version,
        )
        .map_err(|e| format!("Failed to call init(): {:?}", e))?;
    let init_result2 = sink
        .init(
            source_pub_key2,
            &source_init_info2.identity,
            &source_init_info2.nonce,
            source_init_info2.version,
        )
        .map_err(|e| format!("Failed to call init(): {:?}", e))?;

    // Two calls to init() should result in the same identity but different nonces and session IDs.
    if init_result1.sessionInitiationInfo.identity != init_result2.sessionInitiationInfo.identity {
        return Err(format!(
            "identities mismatch between two init() calls: init1={:?}, init2={:?}",
            init_result1.sessionInitiationInfo.identity, init_result2.sessionInitiationInfo.identity
        ));
    }
    if init_result1.sessionInitiationInfo.nonce == init_result2.sessionInitiationInfo.nonce {
        return Err(format!(
            "nonces match between two init() calls, both are {:?}",
            init_result1.sessionInitiationInfo.nonce
        ));
    }
    if init_result1.sessionInfo.sessionId == init_result2.sessionInfo.sessionId {
        return Err(format!(
            "session IDs match between two init() calls, both are {:?}",
            init_result1.sessionInfo.sessionId
        ));
    }

    Ok(())
}

rdroidtest::test_main!();
