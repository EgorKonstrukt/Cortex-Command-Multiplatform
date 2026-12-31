#include "NetCrypto.h"

#include "../../external/sources/monocypher/monocypher.h"

#include <cstring>
#include <limits>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <fstream>
#endif

namespace RTE {

	namespace NetCrypto {

		namespace {

			void WriteU32(uint8_t* out, uint32_t value) {
				out[0] = static_cast<uint8_t>(value & 0xFFU);
				out[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
				out[2] = static_cast<uint8_t>((value >> 16) & 0xFFU);
				out[3] = static_cast<uint8_t>((value >> 24) & 0xFFU);
			}

			void WriteU16(uint8_t* out, uint16_t value) {
				out[0] = static_cast<uint8_t>(value & 0xFFU);
				out[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
			}

		} // namespace

		bool RandomBytes(uint8_t* out, size_t size) {
			if (size == 0) {
				return true;
			}
			if (out == nullptr) {
				return false;
			}
#if defined(_WIN32)
			if (size > static_cast<size_t>(std::numeric_limits<ULONG>::max())) {
				return false;
			}
			return BCryptGenRandom(nullptr, out, static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
			std::ifstream file("/dev/urandom", std::ios::in | std::ios::binary);
			if (!file.is_open()) {
				return false;
			}
			file.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(size));
			return file.gcount() == static_cast<std::streamsize>(size);
#endif
		}

		bool GenerateKeyPair(PublicKey& outPublic, SecretKey& outSecret) {
			outPublic.fill(0);
			outSecret.fill(0);
			if (!RandomBytes(outSecret.data(), outSecret.size())) {
				outSecret.fill(0);
				return false;
			}
			crypto_x25519_public_key(outPublic.data(), outSecret.data());
			return true;
		}

		bool DerivePublicKey(const SecretKey& secret, PublicKey& outPublic) {
			outPublic.fill(0);
			crypto_x25519_public_key(outPublic.data(), secret.data());
			return true;
		}

		bool ComputeKeyExchange(const SecretKey& mySecret, const PublicKey& theirPublic, Key& outSharedKey) {
			outSharedKey.fill(0);
			uint8_t rawShared[32] = {};
			crypto_x25519(rawShared, mySecret.data(), theirPublic.data());
			if (IsAllZero(rawShared, sizeof(rawShared))) {
				Wipe(rawShared, sizeof(rawShared));
				return false;
			}
			crypto_blake2b(outSharedKey.data(), outSharedKey.size(), rawShared, sizeof(rawShared));
			Wipe(rawShared, sizeof(rawShared));
			return true;
		}

		bool Hash(uint8_t* out, size_t outSize, const uint8_t* message, size_t messageSize) {
			if (out == nullptr || outSize == 0 || outSize > 64 || (messageSize > 0 && message == nullptr)) {
				return false;
			}
			crypto_blake2b(out, outSize, message, messageSize);
			return true;
		}

		bool HashKeyed(uint8_t* out, size_t outSize, const uint8_t* key, size_t keySize, const uint8_t* message, size_t messageSize) {
			if (out == nullptr || outSize == 0 || outSize > 64 || keySize > 64 || (keySize > 0 && key == nullptr) || (messageSize > 0 && message == nullptr)) {
				return false;
			}
			crypto_blake2b_keyed(out, outSize, key, keySize, message, messageSize);
			return true;
		}

		bool DerivePasswordKey(std::string_view password, const uint8_t* salt, size_t saltSize, Key& outKey) {
			outKey.fill(0);
			if (password.empty() || password.size() > c_MaxPasswordBytes || salt == nullptr || saltSize < 8 || saltSize > 64) {
				return false;
			}
			crypto_argon2_config config{};
			config.algorithm = CRYPTO_ARGON2_ID;
			config.nb_blocks = c_Argon2Blocks;
			config.nb_passes = c_Argon2Passes;
			config.nb_lanes = c_Argon2Lanes;
			crypto_argon2_inputs inputs{};
			inputs.pass = reinterpret_cast<const uint8_t*>(password.data());
			inputs.pass_size = static_cast<uint32_t>(password.size());
			inputs.salt = salt;
			inputs.salt_size = static_cast<uint32_t>(saltSize);
			std::vector<uint8_t> work(static_cast<size_t>(config.nb_blocks) * 1024ULL + 1024ULL);
			crypto_argon2(outKey.data(), static_cast<uint32_t>(outKey.size()), work.data(), config, inputs, crypto_argon2_no_extras);
			Wipe(work.data(), work.size());
			return true;
		}

		bool ComputePasswordProofWithKey(const Key& passwordKey, const uint8_t* context, size_t contextSize, const uint8_t challenge[c_ChallengeBytes], Digest& outProof) {
			outProof.fill(0);
			if (challenge == nullptr || (contextSize > 0 && context == nullptr)) {
				return false;
			}
			std::vector<uint8_t> message;
			message.reserve(8 + contextSize + c_ChallengeBytes);
			static constexpr uint8_t c_ProofDomain[8] = {'C', 'C', 'N', 'P', '9', 'P', 'W', '1'};
			message.insert(message.end(), c_ProofDomain, c_ProofDomain + sizeof(c_ProofDomain));
			if (contextSize > 0) {
				message.insert(message.end(), context, context + contextSize);
			}
			message.insert(message.end(), challenge, challenge + c_ChallengeBytes);
			const bool ok = HashKeyed(outProof.data(), outProof.size(), passwordKey.data(), passwordKey.size(), message.data(), message.size());
			Wipe(message.data(), message.size());
			return ok;
		}

		bool ComputePasswordProof(std::string_view password, const uint8_t* context, size_t contextSize, const uint8_t challenge[c_ChallengeBytes], Digest& outProof) {
			outProof.fill(0);
			if (challenge == nullptr || (contextSize > 0 && context == nullptr)) {
				return false;
			}
			Key passwordKey{};
			if (!DerivePasswordKey(password, challenge, 16, passwordKey)) {
				return false;
			}
			const bool ok = ComputePasswordProofWithKey(passwordKey, context, contextSize, challenge, outProof);
			WipeKey(passwordKey);
			return ok;
		}

		bool MixPasswordKey(const Key& passwordKey, const Key& sharedKey, Key& outBoundKey) {
			outBoundKey.fill(0);
			uint8_t message[8 + 32] = {};
			static constexpr uint8_t c_MixDomain[8] = {'C', 'C', 'N', 'P', '9', 'P', 'S', 'K'};
			std::memcpy(message, c_MixDomain, sizeof(c_MixDomain));
			std::memcpy(message + sizeof(c_MixDomain), sharedKey.data(), sharedKey.size());
			const bool ok = HashKeyed(outBoundKey.data(), outBoundKey.size(), passwordKey.data(), passwordKey.size(), message, sizeof(message));
			Wipe(message, sizeof(message));
			if (!ok) {
				outBoundKey.fill(0);
			}
			return ok;
		}

		bool VerifyPasswordProof(std::string_view password, const uint8_t* context, size_t contextSize, const uint8_t challenge[c_ChallengeBytes], const Digest& expectedProof) {
			Digest computed{};
			if (!ComputePasswordProof(password, context, contextSize, challenge, computed)) {
				return false;
			}
			const bool equal = Verify32(computed.data(), expectedProof.data());
			WipeDigest(computed);
			return equal;
		}

		bool DeriveSessionKeys(const Key& sharedKey, const uint8_t* context, size_t contextSize,
		                       Key& outClientToHostKey, Key& outHostToClientKey,
		                       Key& outClientToHostUdpMacKey, Key& outHostToClientUdpMacKey) {
			outClientToHostKey.fill(0);
			outHostToClientKey.fill(0);
			outClientToHostUdpMacKey.fill(0);
			outHostToClientUdpMacKey.fill(0);
			if (context == nullptr || contextSize == 0 || contextSize > 1024) {
				return false;
			}
			uint8_t controlMaterial[64] = {};
			static constexpr uint8_t c_ControlDomain[8] = {'C', 'C', 'N', 'P', '9', 'C', 'T', 'L'};
			std::vector<uint8_t> message;
			message.reserve(8 + contextSize);
			message.insert(message.end(), c_ControlDomain, c_ControlDomain + sizeof(c_ControlDomain));
			message.insert(message.end(), context, context + contextSize);
			if (!HashKeyed(controlMaterial, sizeof(controlMaterial), sharedKey.data(), sharedKey.size(), message.data(), message.size())) {
				Wipe(controlMaterial, sizeof(controlMaterial));
				return false;
			}
			std::memcpy(outClientToHostKey.data(), controlMaterial, 32);
			std::memcpy(outHostToClientKey.data(), controlMaterial + 32, 32);
			Wipe(controlMaterial, sizeof(controlMaterial));

			uint8_t udpMaterial[64] = {};
			static constexpr uint8_t c_UdpDomain[8] = {'C', 'C', 'N', 'P', '9', 'U', 'D', 'P'};
			message.clear();
			message.insert(message.end(), c_UdpDomain, c_UdpDomain + sizeof(c_UdpDomain));
			message.insert(message.end(), context, context + contextSize);
			if (!HashKeyed(udpMaterial, sizeof(udpMaterial), sharedKey.data(), sharedKey.size(), message.data(), message.size())) {
				Wipe(udpMaterial, sizeof(udpMaterial));
				Wipe(message.data(), message.size());
				return false;
			}
			std::memcpy(outClientToHostUdpMacKey.data(), udpMaterial, 32);
			std::memcpy(outHostToClientUdpMacKey.data(), udpMaterial + 32, 32);
			Wipe(udpMaterial, sizeof(udpMaterial));
			Wipe(message.data(), message.size());
			return true;
		}

		void MakeNonce(uint64_t sequence, Nonce& outNonce) {
			outNonce.fill(0);
			for (size_t index = 0; index < 8; ++index) {
				outNonce[16 + index] = static_cast<uint8_t>((sequence >> (56 - index * 8)) & 0xFFU);
			}
		}

		bool AeadEncrypt(const Key& key, const Nonce& nonce, const uint8_t* ad, size_t adSize, const uint8_t* plaintext, size_t plaintextSize, std::vector<uint8_t>& outCiphertext, Mac& outMac) {
			outCiphertext.clear();
			outMac.fill(0);
			if ((plaintextSize > 0 && plaintext == nullptr) || (adSize > 0 && ad == nullptr)) {
				return false;
			}
			static const uint8_t emptyByte = 0;
			const uint8_t* input = plaintextSize > 0 ? plaintext : &emptyByte;
			const uint8_t* additional = adSize > 0 ? ad : &emptyByte;
			outCiphertext.resize(plaintextSize);
			crypto_aead_lock(outCiphertext.data(), outMac.data(), key.data(), nonce.data(), additional, adSize, input, plaintextSize);
			return true;
		}

		bool AeadDecrypt(const Key& key, const Nonce& nonce, const uint8_t* ad, size_t adSize, const uint8_t* ciphertext, size_t ciphertextSize, const Mac& mac, std::vector<uint8_t>& outPlaintext) {
			outPlaintext.clear();
			if ((ciphertextSize > 0 && ciphertext == nullptr) || (adSize > 0 && ad == nullptr)) {
				return false;
			}
			static const uint8_t emptyByte = 0;
			const uint8_t* input = ciphertextSize > 0 ? ciphertext : &emptyByte;
			const uint8_t* additional = adSize > 0 ? ad : &emptyByte;
			outPlaintext.resize(ciphertextSize);
			if (crypto_aead_unlock(outPlaintext.data(), mac.data(), key.data(), nonce.data(), additional, adSize, input, ciphertextSize) != 0) {
				outPlaintext.assign(outPlaintext.size(), 0);
				outPlaintext.clear();
				return false;
			}
			return true;
		}

		bool ComputeUdpMac(const Key& key, uint32_t protocolMagic, uint16_t protocolVersion, uint16_t suite, uint32_t sessionToken, uint8_t direction, uint8_t slot, uint32_t tick, const uint8_t* payload, size_t payloadSize, Digest& outMac) {
			outMac.fill(0);
			if (payloadSize > 0 && payload == nullptr) {
				return false;
			}
			static constexpr size_t c_HeaderBytes = 4 + 2 + 2 + 4 + 1 + 1 + 4;
			std::vector<uint8_t> message;
			message.reserve(8 + c_HeaderBytes + payloadSize);
			static constexpr uint8_t c_Domain[8] = {'C', 'C', 'N', 'P', '9', 'U', 'M', '1'};
			message.insert(message.end(), c_Domain, c_Domain + sizeof(c_Domain));
			uint8_t header[c_HeaderBytes] = {};
			WriteU32(header, protocolMagic);
			WriteU16(header + 4, protocolVersion);
			WriteU16(header + 6, suite);
			WriteU32(header + 8, sessionToken);
			header[12] = direction;
			header[13] = slot;
			WriteU32(header + 14, tick);
			message.insert(message.end(), header, header + sizeof(header));
			if (payloadSize > 0) {
				message.insert(message.end(), payload, payload + payloadSize);
			}
			const bool ok = HashKeyed(outMac.data(), outMac.size(), key.data(), key.size(), message.data(), message.size());
			Wipe(message.data(), message.size());
			return ok;
		}

		bool Verify16(const uint8_t a[16], const uint8_t b[16]) {
			return crypto_verify16(a, b) == 0;
		}

		bool Verify32(const uint8_t a[32], const uint8_t b[32]) {
			return crypto_verify32(a, b) == 0;
		}

		bool Verify64(const uint8_t a[64], const uint8_t b[64]) {
			return crypto_verify64(a, b) == 0;
		}

		bool IsAllZero(const uint8_t* data, size_t size) {
			if (data == nullptr) {
				return false;
			}
			uint8_t accumulator = 0;
			for (size_t index = 0; index < size; ++index) {
				accumulator = static_cast<uint8_t>(accumulator | data[index]);
			}
			return accumulator == 0;
		}

		void Wipe(void* data, size_t size) {
			if (data != nullptr && size > 0) {
				crypto_wipe(data, size);
			}
		}

		void WipeString(std::string& value) {
			if (!value.empty()) {
				Wipe(value.data(), value.size()); // crypto_wipe: best-effort compiler-resistant overwrite.
				value.clear();
			}
		}

		void WipeKey(Key& key) {
			crypto_wipe(key.data(), key.size());
			key.fill(0);
		}

		void WipeSecret(SecretKey& key) {
			crypto_wipe(key.data(), key.size());
			key.fill(0);
		}

		void WipeDigest(Digest& digest) {
			crypto_wipe(digest.data(), digest.size());
			digest.fill(0);
		}

	} // namespace NetCrypto

} // namespace RTE
