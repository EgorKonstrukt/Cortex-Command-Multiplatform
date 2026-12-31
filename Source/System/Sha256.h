#pragma once

#include "../../external/sources/sha256/sha-256.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace RTE {

	/// Thin wrapper around the vendored public-domain/0BSD SHA-256 implementation
	/// (external/sources/sha256, see README.md/Licences/sha-256.txt). No custom crypto.
	namespace Sha256 {

		inline constexpr size_t c_DigestBytes = 32;

		using Digest = std::array<uint8_t, c_DigestBytes>;

		/// Computes the SHA-256 digest of a contiguous byte range.
		void HashBytes(const uint8_t* data, size_t size, Digest& outDigest);
		Digest HashBytes(std::span<const uint8_t> data);

		/// Returns lowercase hexadecimal representation (64 chars).
		std::string ToHex(const Digest& digest);

		/// Parses a 64-character hexadecimal digest (case-insensitive). Rejects anything else.
		bool FromHex(std::string_view hex, Digest& outDigest);

		/// Constant-length equality helper (digest comparison for verification only; not secret data).
		bool Equal(const Digest& left, const Digest& right);

		/// Streaming SHA-256 hasher (Init via constructor/Reset, Update any number of times, Final once).
		class Hasher {

		public:
			Hasher();
			~Hasher();

			Hasher(const Hasher&) = delete;
			Hasher& operator=(const Hasher&) = delete;

			void Reset();
			void Update(const uint8_t* data, size_t size);
			void Update(std::span<const uint8_t> data);
			/// Finalizes the hash and returns the digest. Calling Final twice returns the same digest.
			Digest Final();

		private:
			struct Sha_256 m_Context {};
			Digest m_Digest{};
			bool m_Finalized = false;
			bool m_Initialized = false;
			void EnsureInitialized();
		};

	} // namespace Sha256

} // namespace RTE
