#include "Sha256.h"

#include <algorithm>
#include <cstring>

namespace RTE {

	namespace Sha256 {

		void HashBytes(const uint8_t* data, size_t size, Digest& outDigest) {
			outDigest.fill(0);
			calc_sha_256(outDigest.data(), data, size);
		}

		Digest HashBytes(std::span<const uint8_t> data) {
			Digest digest{};
			HashBytes(data.data() ? data.data() : reinterpret_cast<const uint8_t*>(""), data.size(), digest);
			return digest;
		}

		std::string ToHex(const Digest& digest) {
			static constexpr char c_HexDigits[] = "0123456789abcdef";
			std::string text;
			text.resize(c_DigestBytes * 2);
			for (size_t index = 0; index < c_DigestBytes; ++index) {
				const uint8_t value = digest[index];
				text[index * 2] = c_HexDigits[(value >> 4) & 0x0FU];
				text[index * 2 + 1] = c_HexDigits[value & 0x0FU];
			}
			return text;
		}

		bool FromHex(std::string_view hex, Digest& outDigest) {
			if (hex.size() != c_DigestBytes * 2) {
				return false;
			}
			auto hexValue = [](char character) -> int {
				if (character >= '0' && character <= '9') {
					return character - '0';
				}
				if (character >= 'a' && character <= 'f') {
					return character - 'a' + 10;
				}
				if (character >= 'A' && character <= 'F') {
					return character - 'A' + 10;
				}
				return -1;
			};
			Digest parsed{};
			for (size_t index = 0; index < c_DigestBytes; ++index) {
				const int high = hexValue(hex[index * 2]);
				const int low = hexValue(hex[index * 2 + 1]);
				if (high < 0 || low < 0) {
					return false;
				}
				parsed[index] = static_cast<uint8_t>((high << 4) | low);
			}
			outDigest = parsed;
			return true;
		}

		bool Equal(const Digest& left, const Digest& right) {
			uint8_t difference = 0;
			for (size_t index = 0; index < c_DigestBytes; ++index) {
				difference |= static_cast<uint8_t>(left[index] ^ right[index]);
			}
			return difference == 0;
		}

		Hasher::Hasher() = default;
		Hasher::~Hasher() = default;

		void Hasher::EnsureInitialized() {
			if (!m_Initialized) {
				sha_256_init(&m_Context, m_Digest.data());
				m_Initialized = true;
			}
		}

		void Hasher::Reset() {
			m_Digest.fill(0);
			m_Finalized = false;
			m_Initialized = false;
			EnsureInitialized();
		}

		void Hasher::Update(const uint8_t* data, size_t size) {
			if (m_Finalized || size == 0) {
				return;
			}
			EnsureInitialized();
			sha_256_write(&m_Context, data ? data : reinterpret_cast<const uint8_t*>(""), size);
		}

		void Hasher::Update(std::span<const uint8_t> data) {
			Update(data.data(), data.size());
		}

		Digest Hasher::Final() {
			EnsureInitialized();
			if (!m_Finalized) {
				sha_256_close(&m_Context);
				m_Finalized = true;
			}
			return m_Digest;
		}

	} // namespace Sha256

} // namespace RTE
