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

#define LOG_TAG "keymint_1_mlkem_test"

#include <cutils/log.h>
#include <gtest/gtest.h>
#include <iostream>
#include <tuple>
#include <vector>

#include <openssl/bytestring.h>
#include <openssl/mem.h>
#include <openssl/mlkem.h>
#include <openssl/x509.h>

#include <android-base/logging.h>
#include <android/binder_manager.h>

#include "KeyMintAidlTestBase.h"

namespace aidl::android::hardware::security::keymint::test {

const std::string kSeed =
        hex2str("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
                "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f");
static const std::map<MlKemVariant, std::string> kPkcs8SeedData = {
        {MlKemVariant::ML_KEM_768,
         hex2str("3054"                // SEQUENCE len 84 {
                 "020100"              // INTEGER 0 (Version)
                 "300b"                // SEQUENCE len 11 (privateKeyAlgorithm) {
                 "0609"                // OBJECT_IDENTIFIER len 9
                 "608648016503040402"  //  2.16.840.1.101.3.4.4.2
                 // }
                 "0442"  // OCTET STRING len 66
                 "8040"  // tag 0 primitive len 64
                 "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"  // seed value
                 "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f")},
        {MlKemVariant::ML_KEM_1024,
         hex2str("3054"                // SEQUENCE len 84 {
                 "020100"              // INTEGER 0 (Version)
                 "300b"                // SEQUENCE len 11 (privateKeyAlgorithm) {
                 "0609"                // OBJECT_IDENTIFIER len 9
                 "608648016503040403"  //  2.16.840.1.101.3.4.4.3
                 // }
                 "0442"  // OCTET STRING len 66
                 "8040"  // tag 0 primitive len 64
                 "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"  // seed value
                 "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f")},
};
const MlKemVariant kVariants[] = {MlKemVariant::ML_KEM_768, MlKemVariant::ML_KEM_1024};

class MlKemTest : public KeyMintAidlTestBase {
  public:
    void SetUp() {
        KeyMintAidlTestBase::SetUp();
        if (!MlKemSupported()) {
            GTEST_SKIP() << "ML-KEM support not required";
        }
    }

    static AuthorizationSetBuilder KeyParams(MlKemVariant variant) {
        return AuthorizationSetBuilder()
                .Authorization(TAG_ALGORITHM, Algorithm::ML_KEM)
                .Authorization(TAG_ML_KEM_VARIANT, variant)
                .Authorization(TAG_PURPOSE, KeyPurpose::DECAPSULATE)
                .Authorization(TAG_NO_AUTH_REQUIRED)
                .SetDefaultValidity();
    }

    AuthorizationSetBuilder ImportParams() {
        return AuthorizationSetBuilder()
                .Authorization(TAG_ALGORITHM, Algorithm::ML_KEM)
                .Authorization(TAG_PURPOSE, KeyPurpose::DECAPSULATE)
                .Authorization(TAG_NO_AUTH_REQUIRED)
                .SetDefaultValidity();
    }

    void CheckMlKemKey(MlKemVariant variant, KeyOrigin origin) {
        EXPECT_GT(key_blob_.size(), 0U);

        CheckCommonParams(key_characteristics_, origin);
        CheckCharacteristics(key_blob_, key_characteristics_);
        EXPECT_GT(cert_chain_.size(), 0);

        AuthorizationSet crypto_params = SecLevelAuthorizations(key_characteristics_);
        EXPECT_TRUE(crypto_params.Contains(TAG_ALGORITHM, Algorithm::ML_KEM));
        EXPECT_TRUE(crypto_params.Contains(TAG_ML_KEM_VARIANT, variant))
                << "Variant " << variant << " missing";
    }
};

TEST_P(MlKemTest, KeyGeneration) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        vector<uint8_t> key_blob;
        vector<KeyCharacteristics> key_characteristics;
        ErrorCode result = GenerateKey(KeyParams(variant), &key_blob, &key_characteristics);
        ASSERT_EQ(result, ErrorCode::OK);
        KeyBlobDeleter deleter(keymint_, key_blob);

        ASSERT_GT(key_blob.size(), 0U);

        CheckKemParams(key_characteristics);
        CheckCharacteristics(key_blob, key_characteristics);

        EXPECT_GT(cert_chain_.size(), 0);
        // ML-KEM cannot sign, so a self-signed certificate signature cannot be verified.

        AuthorizationSet crypto_params = SecLevelAuthorizations(key_characteristics);
        EXPECT_TRUE(crypto_params.Contains(TAG_ALGORITHM, Algorithm::ML_KEM));
        EXPECT_TRUE(crypto_params.Contains(TAG_ML_KEM_VARIANT, variant))
                << "Variant " << variant << " missing";
    }
}

TEST_P(MlKemTest, KeyGenerationWithAttestation) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        auto challenge = "hello";
        auto app_id = "foo";
        vector<uint8_t> key_blob;
        vector<KeyCharacteristics> key_characteristics;
        ErrorCode result = GenerateKey(
                KeyParams(variant).AttestationChallenge(challenge).AttestationApplicationId(app_id),
                &key_blob, &key_characteristics);
        std::optional<bool> rkpOnly = isRkpOnly();
        if (rkpOnly.has_value() && rkpOnly.value() &&
            result == ErrorCode::ATTESTATION_KEYS_NOT_PROVISIONED) {
            GTEST_SKIP() << "RKP-only devices do not have a factory key";
        }
        ASSERT_EQ(result, ErrorCode::OK);

        KeyBlobDeleter deleter(keymint_, key_blob);
        ASSERT_GT(key_blob.size(), 0U);
        CheckKemParams(key_characteristics);
        CheckCharacteristics(key_blob, key_characteristics);
        EXPECT_GT(cert_chain_.size(), 0);
        EXPECT_TRUE(ChainSignaturesAreValid(cert_chain_));

        AuthorizationSet crypto_params = SecLevelAuthorizations(key_characteristics);
        EXPECT_TRUE(crypto_params.Contains(TAG_ALGORITHM, Algorithm::ML_KEM));
        EXPECT_TRUE(crypto_params.Contains(TAG_ML_KEM_VARIANT, variant))
                << "variant " << variant << " missing";

        AuthorizationSet hw_enforced = HwEnforcedAuthorizations(key_characteristics);
        AuthorizationSet sw_enforced = SwEnforcedAuthorizations(key_characteristics);
        EXPECT_TRUE(verify_attestation_record(AidlVersion(), challenge, app_id, sw_enforced,
                                              hw_enforced, SecLevel(),
                                              cert_chain_[0].encodedCertificate));
    }
}

TEST_P(MlKemTest, KeyGenerationWithKeySize) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        uint32_t key_size = (variant == MlKemVariant::ML_KEM_768) ? 768 : 1024;
        vector<uint8_t> key_blob;
        vector<KeyCharacteristics> key_characteristics;
        // Include a KEY_SIZE tag, which should be dropped
        ErrorCode result = GenerateKey(KeyParams(variant).Authorization(TAG_KEY_SIZE, key_size),
                                       &key_blob, &key_characteristics);
        ASSERT_EQ(result, ErrorCode::OK);

        KeyBlobDeleter deleter(keymint_, key_blob);
        ASSERT_GT(key_blob.size(), 0U);
        CheckKemParams(key_characteristics);
        CheckCharacteristics(key_blob, key_characteristics);

        AuthorizationSet crypto_params = SecLevelAuthorizations(key_characteristics);
        EXPECT_TRUE(crypto_params.Contains(TAG_ALGORITHM, Algorithm::ML_KEM));
        EXPECT_TRUE(crypto_params.Contains(TAG_ML_KEM_VARIANT, variant))
                << "variant " << variant << " missing";
        EXPECT_FALSE(crypto_params.Contains(TAG_KEY_SIZE));
    }
}

TEST_P(MlKemTest, KeyGenerationFailNoVariant) {
    ErrorCode result = GenerateKey(AuthorizationSetBuilder()
                                           .Authorization(TAG_ALGORITHM, Algorithm::ML_KEM)
                                           .Authorization(TAG_PURPOSE, KeyPurpose::DECAPSULATE)
                                           .Authorization(TAG_NO_AUTH_REQUIRED)
                                           .SetDefaultValidity());
    EXPECT_NE(result, ErrorCode::OK);
    EXPECT_TRUE(result == ErrorCode::UNSUPPORTED_ML_KEM_VARIANT ||
                result == ErrorCode::INVALID_ARGUMENT)
            << "result=" << result;
}

TEST_P(MlKemTest, KeyGenerationFailDualPurpose) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        // Can't combine decapsulate with any other purpose.
        ErrorCode result =
                GenerateKey(KeyParams(variant).Authorization(TAG_PURPOSE, KeyPurpose::SIGN));
        EXPECT_EQ(result, ErrorCode::INCOMPATIBLE_PURPOSE);

        result = GenerateKey(KeyParams(variant).Authorization(TAG_PURPOSE, KeyPurpose::DECRYPT));
        EXPECT_EQ(result, ErrorCode::INCOMPATIBLE_PURPOSE);

        result = GenerateKey(KeyParams(variant).Authorization(TAG_PURPOSE, KeyPurpose::ATTEST_KEY));
        EXPECT_EQ(result, ErrorCode::INCOMPATIBLE_PURPOSE);
    }
}

TEST_P(MlKemTest, KeyGenerationFailUnknownVariant) {
    ErrorCode result = GenerateKey(KeyParams(static_cast<MlKemVariant>(44)));
    EXPECT_TRUE(result == ErrorCode::UNSUPPORTED_ML_KEM_VARIANT ||
                result == ErrorCode::INVALID_ARGUMENT)
            << "result=" << result;
}

TEST_P(MlKemTest, DecapsulateOneShot) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        ErrorCode result = GenerateKey(KeyParams(variant));
        ASSERT_EQ(result, ErrorCode::OK);
        ASSERT_GT(cert_chain_.size(), 0);

        std::vector<uint8_t> ciphertext;
        std::vector<uint8_t> expected_shared_secret;
        LocalEncapsulate(cert_chain_[0].encodedCertificate, ciphertext, expected_shared_secret);

        // Call Decapsulate on KeyMint to recover the shared secret
        string ciphertext_str(ciphertext.begin(), ciphertext.end());
        string recovered_shared_secret =
                DecapsulateMessage(key_blob_, ciphertext_str, AuthorizationSetBuilder());

        // Verify shared secret matches
        ASSERT_EQ(recovered_shared_secret.size(), expected_shared_secret.size());
        EXPECT_EQ(0, memcmp(recovered_shared_secret.data(), expected_shared_secret.data(),
                            recovered_shared_secret.size()));
    }
}

TEST_P(MlKemTest, DecapsulateInvalidCiphertext) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        ErrorCode result = GenerateKey(KeyParams(variant));
        ASSERT_EQ(result, ErrorCode::OK);
        ASSERT_GT(cert_chain_.size(), 0);

        std::vector<uint8_t> ciphertext;
        std::vector<uint8_t> expected_shared_secret;
        LocalEncapsulate(cert_chain_[0].encodedCertificate, ciphertext, expected_shared_secret);

        // Modify the ciphertext to make it invalid
        ciphertext[0] ^= 0xFF;

        // Call decapsulate on KeyMint. It should still succeed due to implicit rejection
        // (concept explained in FIPS 203 and implemented in BoringSSL).
        string ciphertext_str(ciphertext.begin(), ciphertext.end());
        string recovered_shared_secret =
                DecapsulateMessage(key_blob_, ciphertext_str, AuthorizationSetBuilder());

        // The recovered shared secret MUST NOT match the expected one
        ASSERT_EQ(recovered_shared_secret.size(), expected_shared_secret.size());
        EXPECT_NE(0, memcmp(recovered_shared_secret.data(), expected_shared_secret.data(),
                            recovered_shared_secret.size()));
    }
}

// Try doing as many decapsulation operations as possible in parallel.
//
// KeyMint implementations may have limited concurrent operation slots, so operations
// beyond capacity may fail (e.g. with TOO_MANY_OPERATIONS or MEMORY_ALLOCATION_FAILED).
// The test verifies that KeyMint gracefully handles capacity exhaustion and remains responsive.
TEST_P(MlKemTest, ParallelDecapsulate) {
    const int count = 16;

    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        // Expect to be able to create the full set of keyblobs.
        vector<vector<uint8_t>> key_blobs;
        vector<vector<uint8_t>> certs;
        for (int i = 0; i < count; i++) {
            vector<uint8_t> key_blob;
            vector<KeyCharacteristics> chars;
            ErrorCode result = GenerateKey(KeyParams(variant), &key_blob, &chars);
            ASSERT_EQ(result, ErrorCode::OK);
            key_blobs.push_back(key_blob);
            ASSERT_GT(cert_chain_.size(), 0);
            certs.push_back(cert_chain_[0].encodedCertificate);
        }

        // Perform local encapsulation using BoringSSL to produce test ciphertexts and
        // shared secrets.
        vector<vector<uint8_t>> ciphertexts;
        vector<vector<uint8_t>> expected_secrets;
        for (int i = 0; i < count; i++) {
            vector<uint8_t> ciphertext;
            vector<uint8_t> expected_secret;
            LocalEncapsulate(certs[i], ciphertext, expected_secret);
            ciphertexts.push_back(ciphertext);
            expected_secrets.push_back(expected_secret);
        }

        // Start concurrent decapsulation operations; implementations may reject operations once
        // concurrent slot limits are reached.
        vector<std::tuple<std::shared_ptr<IKeyMintOperation>, string, string>> active_ops;
        for (int i = 0; i < count; i++) {
            AuthorizationSet out_params;
            std::shared_ptr<IKeyMintOperation> op;
            ErrorCode result = Begin(KeyPurpose::DECAPSULATE, key_blobs[i],
                                     AuthorizationSetBuilder(), &out_params, op);
            if (result == ErrorCode::OK) {
                active_ops.push_back(std::make_tuple(
                        op, string(ciphertexts[i].begin(), ciphertexts[i].end()),
                        string(expected_secrets[i].begin(), expected_secrets[i].end())));
            } else {
                GTEST_LOG_(INFO) << "Begin failed with: " << result;
            }
        }
        size_t op_count = active_ops.size();

        // Finish each active operation and verify that successfully completed decapsulations
        // recover the expected shared secret.
        int success_count = 0;
        for (auto& active_op : active_ops) {
            string recovered_secret;
            ErrorCode result =
                    Finish(&std::get<0>(active_op), std::get<1>(active_op), /* signature= */ {},
                           &recovered_secret, /* HAT = */ std::nullopt,
                           /* timestamp= */ std::nullopt);
            if (result == ErrorCode::OK) {
                EXPECT_EQ(recovered_secret.size(), std::get<2>(active_op).size());
                EXPECT_EQ(0, memcmp(recovered_secret.data(), std::get<2>(active_op).data(),
                                    recovered_secret.size()));
                success_count++;
            } else {
                GTEST_LOG_(INFO) << "Finish failed with: " << result;
            }
        }
        GTEST_LOG_(INFO) << "Successful " << variant << " ops: " << success_count << ", "
                         << "started ops: " << op_count << ", "
                         << "on " << count << " key gens";

        // Delete all key blobs to clean up and confirm the KeyMint device is still responsive.
        for (auto& key_blob : key_blobs) {
            DeleteKey(&key_blob);
        }
    }
}

TEST_P(MlKemTest, ImportRawSeed) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        ErrorCode result = ImportKey(KeyParams(variant), KeyFormat::RAW, kSeed);
        ASSERT_EQ(result, ErrorCode::OK);
        CheckMlKemKey(variant, KeyOrigin::IMPORTED);
    }
}

TEST_P(MlKemTest, ImportRawSeedWrongLen) {
    std::string shortSeed = kSeed.substr(0, 30);
    std::string longSeed = kSeed + "x";
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        ErrorCode result = ImportKey(KeyParams(variant), KeyFormat::RAW, shortSeed);
        EXPECT_NE(result, ErrorCode::OK);
        EXPECT_TRUE(result == ErrorCode::INVALID_INPUT_LENGTH ||
                    result == ErrorCode::UNSUPPORTED_KEY_SIZE ||
                    result == ErrorCode::INVALID_ARGUMENT)
                << "result=" << result;

        result = ImportKey(KeyParams(variant), KeyFormat::RAW, longSeed);
        EXPECT_NE(result, ErrorCode::OK);
        EXPECT_TRUE(result == ErrorCode::INVALID_INPUT_LENGTH ||
                    result == ErrorCode::UNSUPPORTED_KEY_SIZE ||
                    result == ErrorCode::INVALID_ARGUMENT)
                << "result=" << result;
    }
}

TEST_P(MlKemTest, ImportRawSeedUnspecifiedVariant) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        auto params = AuthorizationSetBuilder()
                              .Authorization(TAG_ALGORITHM, Algorithm::ML_KEM)
                              .Authorization(TAG_PURPOSE, KeyPurpose::DECAPSULATE)
                              .Authorization(TAG_NO_AUTH_REQUIRED)
                              .SetDefaultValidity();
        ErrorCode result = ImportKey(params, KeyFormat::RAW, kSeed);
        EXPECT_NE(result, ErrorCode::OK);
        EXPECT_TRUE(result == ErrorCode::UNSUPPORTED_ML_KEM_VARIANT ||
                    result == ErrorCode::INVALID_ARGUMENT)
                << "result=" << result;
    }
}

TEST_P(MlKemTest, ImportWrappedRawSeed) {
    // The helper code to build a wrapped key for import uses the C++ system/keymaster code, which
    // has not been updated to support v6 of the KeyMint HAL.  It therefore does not support
    // Tag::ML_KEM_VARIANT, but that tag is required for secure-import of a `KeyFormat::RAW` key (as
    // that's the only way to distinguish an ML-KEM-768 seed from an ML-KEM-1024 seed).
    // TODO: b/549614142 - add test for import of a wrapped ML-KEM private key raw seed
    GTEST_SKIP() << "TODO: add test for import of a wrapped ML-KEM private key raw seed";
}

TEST_P(MlKemTest, ImportWrappedPkcs8Seed) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);
        string key_data = kPkcs8SeedData.at(variant);

        WrappedKeyInfo info;
        WrapKey({key_data.begin(), key_data.end()}, KeyFormat::PKCS8, ImportParams(), &info);
        ASSERT_EQ(ErrorCode::OK, ImportWrappedKey(info, 0, 0));
        CheckMlKemKey(variant, KeyOrigin::SECURELY_IMPORTED);
    }
}

TEST_P(MlKemTest, ImportPkcs8SeedUnspecifiedVariant) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        string data = kPkcs8SeedData.at(variant);
        ErrorCode result = ImportKey(ImportParams(), KeyFormat::PKCS8, data);
        ASSERT_EQ(result, ErrorCode::OK);
        CheckMlKemKey(variant, KeyOrigin::IMPORTED);
    }
}

TEST_P(MlKemTest, ImportPkcs8SeedMatchingVariant) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        string data = kPkcs8SeedData.at(variant);
        ErrorCode result = ImportKey(ImportParams().Authorization(TAG_ML_KEM_VARIANT, variant),
                                     KeyFormat::PKCS8, data);
        ASSERT_EQ(result, ErrorCode::OK);
        CheckMlKemKey(variant, KeyOrigin::IMPORTED);
    }
}

TEST_P(MlKemTest, ImportPkcs8SeedMismatchVariant) {
    for (const auto& it : kPkcs8SeedData) {
        MlKemVariant variant = it.first;
        SCOPED_TRACE(testing::Message() << variant);

        MlKemVariant wrong = (variant == MlKemVariant::ML_KEM_768) ? MlKemVariant::ML_KEM_1024
                                                                   : MlKemVariant::ML_KEM_768;
        ErrorCode result = ImportKey(ImportParams().Authorization(TAG_ML_KEM_VARIANT, wrong),
                                     KeyFormat::PKCS8, it.second);
        EXPECT_EQ(result, ErrorCode::IMPORT_PARAMETER_MISMATCH);
    }
}

TEST_P(MlKemTest, ImportPkcs8SeedWithKeySize) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        string data = kPkcs8SeedData.at(variant);
        // Include a KEY_SIZE tag, which KeyMint should drop.
        ErrorCode result =
                ImportKey(ImportParams().Authorization(TAG_KEY_SIZE, 123), KeyFormat::PKCS8, data);
        ASSERT_EQ(result, ErrorCode::OK);
        CheckMlKemKey(variant, KeyOrigin::IMPORTED);

        AuthorizationSet crypto_params = SecLevelAuthorizations(key_characteristics_);
        EXPECT_FALSE(crypto_params.Contains(TAG_KEY_SIZE));
    }
}

TEST_P(MlKemTest, GenerateWithRsaAttestKey) {
    AttestationKey attest_key;
    vector<KeyCharacteristics> attest_key_characteristics;
    vector<Certificate> attest_key_cert_chain;
    ASSERT_EQ(
            ErrorCode::OK,
            GenerateAttestKey(
                    AuthorizationSetBuilder().RsaKey(2048, 65537).AttestKey().SetDefaultValidity(),
                    {} /* attestation signing key */, &attest_key.keyBlob,
                    &attest_key_characteristics, &attest_key_cert_chain));
    KeyBlobDeleter attest_deleter(keymint_, attest_key.keyBlob);
    ASSERT_GT(attest_key_cert_chain.size(), 0);
    EXPECT_EQ(attest_key_cert_chain.size(), 1);

    attest_key.issuerSubjectName = make_name_from_str("Android Keystore Key");

    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        vector<uint8_t> attested_key_blob;
        vector<KeyCharacteristics> attested_key_characteristics;
        vector<Certificate> attested_key_cert_chain;

        auto challenge = "challenge";
        auto app_id = "app_id";

        ErrorCode result = GenerateKey(
                KeyParams(variant).AttestationChallenge(challenge).AttestationApplicationId(app_id),
                attest_key, &attested_key_blob, &attested_key_characteristics,
                &attested_key_cert_chain);

        ASSERT_EQ(result, ErrorCode::OK);
        KeyBlobDeleter attested_deleter(keymint_, attested_key_blob);
        ASSERT_GT(attested_key_cert_chain.size(), 0);

        AuthorizationSet hw_enforced = HwEnforcedAuthorizations(attested_key_characteristics);
        AuthorizationSet sw_enforced = SwEnforcedAuthorizations(attested_key_characteristics);
        ASSERT_TRUE(verify_attestation_record(AidlVersion(), challenge, app_id, sw_enforced,
                                              hw_enforced, SecLevel(),
                                              attested_key_cert_chain[0].encodedCertificate));

        EXPECT_FALSE(ChainSignaturesAreValid(attested_key_cert_chain));

        attested_key_cert_chain.push_back(attest_key_cert_chain[0]);
        EXPECT_TRUE(ChainSignaturesAreValid(attested_key_cert_chain));
        EXPECT_EQ(attested_key_cert_chain.size(), 2);
    }
}

TEST_P(MlKemTest, GenerateWithEcAttestKey) {
    AttestationKey attest_key;
    vector<KeyCharacteristics> attest_key_characteristics;
    vector<Certificate> attest_key_cert_chain;
    ASSERT_EQ(ErrorCode::OK,
              GenerateAttestKey(AuthorizationSetBuilder()
                                        .EcdsaKey(EcCurve::P_256)
                                        .AttestKey()
                                        .SetDefaultValidity(),
                                {} /* attestation signing key */, &attest_key.keyBlob,
                                &attest_key_characteristics, &attest_key_cert_chain));
    KeyBlobDeleter attest_deleter(keymint_, attest_key.keyBlob);
    ASSERT_GT(attest_key_cert_chain.size(), 0);
    EXPECT_EQ(attest_key_cert_chain.size(), 1);

    attest_key.issuerSubjectName = make_name_from_str("Android Keystore Key");

    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        vector<uint8_t> attested_key_blob;
        vector<KeyCharacteristics> attested_key_characteristics;
        vector<Certificate> attested_key_cert_chain;

        auto challenge = "challenge";
        auto app_id = "app_id";

        ErrorCode result = GenerateKey(
                KeyParams(variant).AttestationChallenge(challenge).AttestationApplicationId(app_id),
                attest_key, &attested_key_blob, &attested_key_characteristics,
                &attested_key_cert_chain);

        ASSERT_EQ(result, ErrorCode::OK);
        KeyBlobDeleter attested_deleter(keymint_, attested_key_blob);

        ASSERT_GT(attested_key_cert_chain.size(), 0);

        AuthorizationSet hw_enforced = HwEnforcedAuthorizations(attested_key_characteristics);
        AuthorizationSet sw_enforced = SwEnforcedAuthorizations(attested_key_characteristics);

        ASSERT_TRUE(verify_attestation_record(AidlVersion(), challenge, app_id, sw_enforced,
                                              hw_enforced, SecLevel(),
                                              attested_key_cert_chain[0].encodedCertificate));

        EXPECT_FALSE(ChainSignaturesAreValid(attested_key_cert_chain));

        attested_key_cert_chain.push_back(attest_key_cert_chain[0]);
        EXPECT_TRUE(ChainSignaturesAreValid(attested_key_cert_chain));
        EXPECT_EQ(attested_key_cert_chain.size(), 2);
    }
}

INSTANTIATE_KEYMINT_AIDL_TEST(MlKemTest);

class StrongBoxMlKemTest : public KeyMintAidlTestBase {
  public:
    void SetUp() {
        KeyMintAidlTestBase::SetUp();
        if (SecLevel() != SecurityLevel::STRONGBOX) {
            GTEST_SKIP() << "StrongBox-specific test";
        }
    }
};

TEST_P(StrongBoxMlKemTest, KeyGenerationFails) {
    for (MlKemVariant variant : kVariants) {
        SCOPED_TRACE(testing::Message() << variant);

        ErrorCode result = GenerateKey(MlKemTest::KeyParams(variant));
        EXPECT_NE(result, ErrorCode::OK) << "StrongBox should reject ML-KEM";
    }
}

INSTANTIATE_KEYMINT_AIDL_TEST(StrongBoxMlKemTest);

}  // namespace aidl::android::hardware::security::keymint::test
