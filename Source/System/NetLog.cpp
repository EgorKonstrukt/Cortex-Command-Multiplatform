#include "NetLog.h"

#include "NetProtocol.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>

namespace RTE {

	namespace {

		bool IsSensitiveKey(std::string_view key) {
			std::string lower;
			lower.reserve(key.size());
			for (char character: key) {
				lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
			}
			// Non-secret status labels that would otherwise match a sensitive substring: `host_auth` is a
			// fixed enum label (none|password|unauthenticated), never a credential. Every other key that
			// contains `auth` (e.g. `auth`, `auth_proof`, `authorization`) stays redacted.
			if (lower == "host_auth") {
				return false;
			}
			return lower.find("password") != std::string::npos || lower.find("secret") != std::string::npos || lower.find("token") != std::string::npos || lower.find("key") != std::string::npos || lower.find("chat") != std::string::npos || lower.find("auth") != std::string::npos;
		}

	} // namespace

	NetLog& NetLog::Instance() {
		static NetLog instance;
		return instance;
	}

	NetLog::~NetLog() {
		Shutdown();
	}

	uint64_t NetLog::GetMonotonicMs() {
		return NetProtocol::GetMonotonicTimeMicroseconds() / 1000ULL;
	}

	std::string NetLog::SanitizeValue(std::string_view value, size_t maxBytes) {
		std::string out;
		out.reserve(std::min(value.size(), maxBytes));
		for (char character: value) {
			const unsigned char byte = static_cast<unsigned char>(character);
			if (out.size() >= maxBytes) {
				break;
			}
			if (byte < 0x20U || byte == 0x7FU) {
				out.push_back('_');
			} else if (character == ' ' || character == '\t' || character == '\r' || character == '\n') {
				out.push_back('_');
			} else {
				out.push_back(character);
			}
		}
		return out;
	}

	std::string NetLog::RedactValue(std::string_view key, std::string_view value) {
		if (IsSensitiveKey(key)) {
			return "<redacted>";
		}
		return SanitizeValue(value);
	}

	void NetLog::Configure(const std::string& path, bool enableStderr, uint64_t maxFileBytes) {
		Shutdown();
		m_Path = path;
		m_StderrEnabled = enableStderr;
		m_MaxFileBytes = maxFileBytes < 256ULL ? 256ULL : maxFileBytes;
		m_Configured = true;
		if (!m_Path.empty()) {
			OpenFile();
		}
	}

	void NetLog::Shutdown() {
		if (m_File.is_open()) {
			m_File.flush();
			m_File.close();
		}
		m_FileBytes = 0;
		m_Path.clear();
		m_MaxFileBytes = c_MaxFileBytes;
	}

	void NetLog::OpenFile() {
		if (m_Path.empty()) {
			return;
		}
		m_File.open(m_Path, std::ios::out | std::ios::app | std::ios::binary);
		if (!m_File.is_open()) {
			std::cerr << "NETLOG: failed to open " << SanitizeValue(m_Path, 160) << std::endl;
			return;
		}
		std::error_code error;
		const auto size = std::filesystem::file_size(m_Path, error);
		m_FileBytes = error ? 0ULL : static_cast<uint64_t>(size);
	}

	void NetLog::RotateFile() {
		if (!m_File.is_open()) {
			return;
		}
		m_File.flush();
		m_File.close();
		std::error_code error;
		const std::string rotated = m_Path + ".1";
		std::filesystem::remove(rotated, error);
		std::filesystem::rename(m_Path, rotated, error);
		m_FileBytes = 0;
		OpenFile();
	}

	void NetLog::WriteLine(const std::string& line) {
		std::string bounded = line;
		if (bounded.size() > NetProtocol::c_NetLogMaxLineBytes) {
			bounded.resize(NetProtocol::c_NetLogMaxLineBytes);
		}
		if (m_StderrEnabled) {
			std::cerr << "NETLOG " << bounded << std::endl;
		}
		if (m_File.is_open()) {
			if (m_FileBytes + bounded.size() + 1 > m_MaxFileBytes) {
				RotateFile();
				if (!m_File.is_open()) {
					return;
				}
			}
			m_File << bounded << '\n';
			m_File.flush(); // keep structured logs visible for liveness/status polling and durable on crash
			m_FileBytes += bounded.size() + 1;
		}
	}

	std::string NetLog::FormatLine(uint64_t tick, std::string_view event, std::string_view keyValues, uint64_t timestampMs) {
		constexpr size_t maxLine = static_cast<size_t>(NetProtocol::c_NetLogMaxLineBytes);
		std::string line;
		line.reserve(96 + keyValues.size());
		line += "ts_ms=" + std::to_string(timestampMs);
		line += " tick=" + std::to_string(tick);
		line += " event=" + SanitizeValue(event, 64);
		if (!keyValues.empty() && line.size() + 1 < maxLine) {
			line += ' ';
			const size_t remaining = maxLine - line.size();
			std::string safeFields;
			safeFields.reserve(std::min(keyValues.size(), remaining));
			size_t pos = 0;
			while (pos < keyValues.size() && safeFields.size() < remaining) {
				while (pos < keyValues.size() && keyValues[pos] == ' ') {
					++pos;
				}
				if (pos >= keyValues.size()) {
					break;
				}
				const size_t start = pos;
				while (pos < keyValues.size() && keyValues[pos] != ' ') {
					++pos;
				}
				const std::string_view token = keyValues.substr(start, pos - start);
				std::string rendered;
				const size_t equals = token.find('=');
				if (equals == std::string_view::npos) {
					rendered = SanitizeValue(token, 96);
				} else {
					const std::string_view key = token.substr(0, equals);
					const std::string_view value = token.substr(equals + 1);
					rendered = SanitizeValue(key, 48) + "=" + RedactValue(key, value);
				}
				if (!safeFields.empty()) {
					if (safeFields.size() + 1 > remaining) {
						break;
					}
					safeFields += ' ';
				}
				if (safeFields.size() + rendered.size() > remaining) {
					safeFields += rendered.substr(0, remaining - safeFields.size());
					break;
				}
				safeFields += rendered;
			}
			line += safeFields;
		}
		if (line.size() > maxLine) {
			line.resize(maxLine);
		}
		return line;
	}

	void NetLog::Log(uint64_t tick, std::string_view event, std::string_view keyValues) {
		WriteLine(FormatLine(tick, event, keyValues, GetMonotonicMs()));
	}

	void NetLog::LogFields(uint64_t tick, std::string_view event, const std::vector<std::pair<std::string, std::string>>& fields) {
		std::string keyValues;
		for (const auto& field: fields) {
			if (!keyValues.empty()) {
				keyValues += ' ';
			}
			keyValues += SanitizeValue(field.first, 48);
			keyValues += '=';
			keyValues += RedactValue(field.first, field.second);
		}
		Log(tick, event, keyValues);
	}

} // namespace RTE
