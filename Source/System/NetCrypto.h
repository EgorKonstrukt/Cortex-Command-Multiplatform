#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace RTE {

	/// Thin wrapper over the vendored Monocypher 4.0.2 primitives (X25519, XChaCha20-Poly1305,
	/// BLAKE2b, Argon2id) for Phase 9 tournament transport security. No custom crypto/math, no floats.
	/// All random bytes come from the platform CSPRNG (never the simulation RNG).
	namespace NetCrypto {

		using Key = std::array<uint8_t, 32>;
		using PublicKey = std::array<uint8_t, 32>;
		using SecretKey = std::array<uint8_t, 32>;
		using Nonce = std::array<uint8_t, 24>;
		using Mac = std::array<uint8_t, 16>;
		using Digest = std::array<uint8_t, 32>;

		/// Crypto suite identifier negotiated in the secure handshake.
		/// Suite 1 = X25519 key exchange + BLAKE2b KDF + XChaCha20-Poly1305 AEAD control + BLAKE2b keyed UDP MAC + Argon2id password proof.
		inline constexpr uint16_t c_CryptoSuiteId = 0x0001;

		/// Client/host capability bits advertised in HandshakeCapabilities.
		inline constexpr uint16_t c_CapabilityAeadControl = 0x0001;
		inline constexpr uint16_t c_CapabilityPasswordChallenge = 0x0002;
		inline constexpr uint16_t c_CapabilityUdpMac = 0x0004;
		inline constexpr uint16_t c_SupportedCapabilities = c_CapabilityAeadControl | c_CapabilityPasswordChallenge | c_CapabilityUdpMac;

		inline constexpr size_t c_KeyBytes = 32;
		inline constexpr size_t c_PublicKeyBytes = 32;
		inline constexpr size_t c_SecretKeyBytes = 32;
		inline constexpr size_t c_NonceBytes = 24;
		inline constexpr size_t c_MacBytes = 16;
		inline constexpr size_t c_DigestBytes = 32;
		inline constexpr size_t c_ChallengeBytes = 32;
		inline constexpr uint32_t c_Argon2Blocks = 4096; //!< 4 MiB memory-hard password derivation (3 passes, 1 lane, Argon2id).
		inline constexpr uint32_t c_Argon2Passes = 3;
		inline constexpr uint32_t c_Argon2Lanes = 1;
		inline constexpr size_t c_MaxPasswordBytes = 64; //!< Unified UI/crypto/env password byte cap.

		/// Fills out with platform CSPRNG bytes. Never used for simulation RNG.
		bool RandomBytes(uint8_t* out, size_t size);

		/// Generates an X25519 key pair from the platform CSPRNG.
		bool GenerateKeyPair(PublicKey& outPublic, SecretKey& outSecret);

		/// Derives the X25519 public key from a 32-byte secret key (used by deterministic test vectors).
		bool DerivePublicKey(const SecretKey& secret, PublicKey& outPublic);

		/// Computes the X25519 shared secret and derives a uniformly random 32-byte key from it (BLAKE2b).
		/// Fails on all-zero shared secrets (low-order peer public keys).
		bool ComputeKeyExchange(const SecretKey& mySecret, const PublicKey& theirPublic, Key& outSharedKey);

		/// General BLAKE2b hash (outSize 1..64) and keyed BLAKE2b MAC/KDF (keySize 0..64, outSize 1..64).
		bool Hash(uint8_t* out, size_t outSize, const uint8_t* message, size_t messageSize);
		bool HashKeyed(uint8_t* out, size_t outSize, const uint8_t* key, size_t keySize, const uint8_t* message, size_t messageSize);

		/// Derives a 32-byte password key with Argon2id (salt = 16-byte per-connection challenge prefix).
		bool DerivePasswordKey(std::string_view password, const uint8_t* salt, size_t saltSize, Key& outKey);

		/// Computes the challenge-response proof without sending the password: Argon2id(password, salt) then
		/// keyed BLAKE2b over context. Salt is the first 16 bytes of the challenge carried in context.
		bool ComputePasswordProof(std::string_view password, const uint8_t* context, size_t contextSize, const uint8_t challenge[c_ChallengeBytes], Digest& outProof);

		/// Computes the password proof using an already-derived Argon2id PasswordKey (avoids a second KDF
		/// run when the caller also mixes the key into the session key derivation).
		bool ComputePasswordProofWithKey(const Key& passwordKey, const uint8_t* context, size_t contextSize, const uint8_t challenge[c_ChallengeBytes], Digest& outProof);

		/// Mixes the Argon2id PasswordKey into the X25519 shared key for password-authenticated sessions:
		/// outBoundKey = BLAKE2b_keyed(32, key=PasswordKey, "CCNP9PSK" || sharedKey). The host cannot produce
		/// valid key-confirmation tags without knowing the password (host authentication).
		bool MixPasswordKey(const Key& passwordKey, const Key& sharedKey, Key& outBoundKey);

		/// Recomputes and constant-time verifies a password proof.
		bool VerifyPasswordProof(std::string_view password, const uint8_t* context, size_t contextSize, const uint8_t challenge[c_ChallengeBytes], const Digest& expectedProof);

		/// Derives directional control keys and directional UDP MAC keys from the shared key and binding context.
		bool DeriveSessionKeys(const Key& sharedKey, const uint8_t* context, size_t contextSize,
		                       Key& outClientToHostKey, Key& outHostToClientKey,
		                       Key& outClientToHostUdpMacKey, Key& outHostToClientUdpMacKey);

		/// Builds a 24-byte XChaCha20-Poly1305 nonce from a monotonic sequence (first 16 bytes zero, last 8 big-endian).
		void MakeNonce(uint64_t sequence, Nonce& outNonce);

		/// XChaCha20-Poly1305 authenticated encryption/decryption (key 32, nonce 24, MAC 16).
		bool AeadEncrypt(const Key& key, const Nonce& nonce, const uint8_t* ad, size_t adSize, const uint8_t* plaintext, size_t plaintextSize, std::vector<uint8_t>& outCiphertext, Mac& outMac);
		bool AeadDecrypt(const Key& key, const Nonce& nonce, const uint8_t* ad, size_t adSize, const uint8_t* ciphertext, size_t ciphertextSize, const Mac& mac, std::vector<uint8_t>& outPlaintext);

		/// Token-bound UDP MAC: keyed BLAKE2b-256 over protocol magic/version/suite, session token,
		/// direction, slot, tick and payload bytes. Output is a 32-byte MAC.
		bool ComputeUdpMac(const Key& key, uint32_t protocolMagic, uint16_t protocolVersion, uint16_t suite, uint32_t sessionToken,
		                   uint8_t direction, uint8_t slot, uint32_t tick, const uint8_t* payload, size_t payloadSize, Digest& outMac);

		/// Constant-time verification of 16/32/64-byte values and general all-zero check.
		bool Verify16(const uint8_t a[16], const uint8_t b[16]);
		bool Verify32(const uint8_t a[32], const uint8_t b[32]);
		bool Verify64(const uint8_t a[64], const uint8_t b[64]);
		bool IsAllZero(const uint8_t* data, size_t size);

		/// Best-effort zeroization of sensitive buffers/strings.
		void Wipe(void* data, size_t size);
		void WipeString(std::string& value);
		void WipeKey(Key& key);
		void WipeSecret(SecretKey& key);
		void WipeDigest(Digest& digest);

	} // namespace NetCrypto

} // namespace RTE
