#include "InputScript.h"

#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <system_error>
#include <vector>

using namespace RTE;

namespace {
	bool ParseSigned(std::string_view token, int64_t minValue, int64_t maxValue, int64_t& outValue) {
		if (token.empty()) {
			return false;
		}
		int64_t value = 0;
		const char* begin = token.data();
		const char* end = begin + token.size();
		const auto result = std::from_chars(begin, end, value, 10);
		if (result.ec != std::errc() || result.ptr != end || value < minValue || value > maxValue) {
			return false;
		}
		outValue = value;
		return true;
	}

	bool ParseUnsigned(std::string_view token, uint64_t maxValue, uint64_t& outValue) {
		if (token.empty()) {
			return false;
		}
		uint64_t value = 0;
		const char* begin = token.data();
		const char* end = begin + token.size();
		const auto result = std::from_chars(begin, end, value, 10);
		if (result.ec != std::errc() || result.ptr != end || value > maxValue) {
			return false;
		}
		outValue = value;
		return true;
	}

	bool ParsePair16(std::string_view value, int16_t& outX, int16_t& outY) {
		const size_t comma = value.find(',');
		if (comma == std::string_view::npos || value.find(',', comma + 1) != std::string_view::npos) {
			return false;
		}
		int64_t x = 0;
		int64_t y = 0;
		if (!ParseSigned(value.substr(0, comma), std::numeric_limits<int16_t>::min(), std::numeric_limits<int16_t>::max(), x) || !ParseSigned(value.substr(comma + 1), std::numeric_limits<int16_t>::min(), std::numeric_limits<int16_t>::max(), y)) {
			return false;
		}
		outX = static_cast<int16_t>(x);
		outY = static_cast<int16_t>(y);
		return true;
	}

	bool ParsePair32(std::string_view value, int32_t& outX, int32_t& outY) {
		const size_t comma = value.find(',');
		if (comma == std::string_view::npos || value.find(',', comma + 1) != std::string_view::npos) {
			return false;
		}
		int64_t x = 0;
		int64_t y = 0;
		if (!ParseSigned(value.substr(0, comma), PlayerInputFrame::c_AbsoluteMouseMin, PlayerInputFrame::c_AbsoluteMouseMax, x) || !ParseSigned(value.substr(comma + 1), PlayerInputFrame::c_AbsoluteMouseMin, PlayerInputFrame::c_AbsoluteMouseMax, y)) {
			return false;
		}
		outX = static_cast<int32_t>(x);
		outY = static_cast<int32_t>(y);
		return true;
	}

	bool ParseTripleU8(std::string_view value, uint8_t& outA, uint8_t& outB, uint8_t& outC) {
		const size_t first = value.find(',');
		if (first == std::string_view::npos) {
			return false;
		}
		const size_t second = value.find(',', first + 1);
		if (second == std::string_view::npos || value.find(',', second + 1) != std::string_view::npos) {
			return false;
		}
		uint64_t a = 0;
		uint64_t b = 0;
		uint64_t c = 0;
		if (!ParseUnsigned(value.substr(0, first), 255, a) || !ParseUnsigned(value.substr(first + 1, second - first - 1), 255, b) || !ParseUnsigned(value.substr(second + 1), 255, c)) {
			return false;
		}
		outA = static_cast<uint8_t>(a);
		outB = static_cast<uint8_t>(b);
		outC = static_cast<uint8_t>(c);
		return true;
	}

	std::vector<std::string_view> TokenizeLine(std::string_view line, bool& tooManyTokens) {
		std::vector<std::string_view> tokens;
		tooManyTokens = false;
		size_t pos = 0;
		while (pos < line.size()) {
			while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t' || line[pos] == '\r')) {
				++pos;
			}
			if (pos >= line.size()) {
				break;
			}
			const size_t start = pos;
			while (pos < line.size() && line[pos] != ' ' && line[pos] != '\t' && line[pos] != '\r') {
				++pos;
			}
			if (tokens.size() >= InputScript::c_MaxTokensPerLine) {
				tooManyTokens = true;
				return tokens;
			}
			tokens.push_back(line.substr(start, pos - start));
		}
		return tokens;
	}
} // namespace

void InputScript::Clear() {
	m_FramesByTick.clear();
	m_EntryCount = 0;
	m_MaxTick = 0;
}

bool InputScript::LoadFromFile(const std::string& path, std::string* outError) {
	std::error_code errorCode;
	const std::filesystem::path filePath(path);
	if (!std::filesystem::exists(filePath, errorCode) || errorCode) {
		if (outError) {
			*outError = "file does not exist";
		}
		return false;
	}
	const uintmax_t fileSize = std::filesystem::file_size(filePath, errorCode);
	if (errorCode) {
		if (outError) {
			*outError = "could not determine file size";
		}
		return false;
	}
	if (fileSize > c_MaxFileSizeBytes) {
		if (outError) {
			*outError = "file is larger than the maximum allowed " + std::to_string(c_MaxFileSizeBytes) + " bytes";
		}
		return false;
	}

	std::ifstream input(filePath, std::ios::in | std::ios::binary);
	if (!input.is_open()) {
		if (outError) {
			*outError = "could not open file";
		}
		return false;
	}
	std::string contents;
	contents.resize(static_cast<size_t>(fileSize));
	if (fileSize > 0 && !input.read(contents.data(), static_cast<std::streamsize>(contents.size()))) {
		if (outError) {
			*outError = "could not read file";
		}
		return false;
	}
	return LoadFromString(contents, outError);
}

bool InputScript::LoadFromString(std::string_view text, std::string* outError) {
	Clear();
	if (outError) {
		outError->clear();
	}
	if (text.size() > c_MaxFileSizeBytes) {
		if (outError) {
			*outError = "script is larger than the maximum allowed " + std::to_string(c_MaxFileSizeBytes) + " bytes";
		}
		return false;
	}

	size_t lineNumber = 0;
	size_t pos = 0;
	while (pos <= text.size()) {
		const size_t newline = text.find('\n', pos);
		const size_t end = newline == std::string_view::npos ? text.size() : newline;
		std::string_view rawLine = text.substr(pos, end - pos);
		if (!rawLine.empty() && rawLine.back() == '\r') {
			rawLine.remove_suffix(1);
		}
		pos = newline == std::string_view::npos ? text.size() + 1 : newline + 1;

		if (rawLine.size() > c_MaxLineLength) {
			if (outError) {
				*outError = "line " + std::to_string(lineNumber + 1) + " is longer than " + std::to_string(c_MaxLineLength) + " bytes";
			}
			Clear();
			return false;
		}
		if (++lineNumber > c_MaxLineCount) {
			if (outError) {
				*outError = "script has more than " + std::to_string(c_MaxLineCount) + " lines";
			}
			Clear();
			return false;
		}

		const size_t firstNonSpace = rawLine.find_first_not_of(" \t");
		if (firstNonSpace == std::string_view::npos || rawLine[firstNonSpace] == '#') {
			continue;
		}

		bool tooManyTokens = false;
		const std::vector<std::string_view> tokens = TokenizeLine(rawLine, tooManyTokens);
		if (tooManyTokens) {
			if (outError) {
				*outError = "line " + std::to_string(lineNumber) + " has too many tokens";
			}
			Clear();
			return false;
		}
		if (tokens.size() < 4 || tokens[0] != "tick" || tokens[2] != "slot") {
			if (outError) {
				*outError = "line " + std::to_string(lineNumber) + " must start with 'tick <n> slot <n>'";
			}
			Clear();
			return false;
		}

		int64_t tick = 0;
		uint64_t slotValue = 0;
		if (!ParseSigned(tokens[1], 0, c_MaxTick, tick)) {
			if (outError) {
				*outError = "line " + std::to_string(lineNumber) + " has an invalid tick";
			}
			Clear();
			return false;
		}
		if (!ParseUnsigned(tokens[3], static_cast<uint64_t>(Players::MaxPlayerCount - 1), slotValue)) {
			if (outError) {
				*outError = "line " + std::to_string(lineNumber) + " has an invalid or out-of-range slot";
			}
			Clear();
			return false;
		}
		const int slot = static_cast<int>(slotValue);

		TickData& tickData = m_FramesByTick[tick];
		if (tickData.Present[slot]) {
			if (outError) {
				*outError = "line " + std::to_string(lineNumber) + " duplicates tick " + std::to_string(tick) + " slot " + std::to_string(slot);
			}
			Clear();
			return false;
		}
		PlayerInputFrame frame;
		bool hasField = false;
		for (size_t tokenIndex = 4; tokenIndex < tokens.size(); ++tokenIndex) {
			const std::string_view token = tokens[tokenIndex];
			const size_t equals = token.find('=');
			if (equals == std::string_view::npos || equals == 0 || equals + 1 >= token.size()) {
				if (outError) {
					*outError = "line " + std::to_string(lineNumber) + " has a malformed key=value token";
				}
				Clear();
				return false;
			}
			const std::string_view key = token.substr(0, equals);
			const std::string_view value = token.substr(equals + 1);
			hasField = true;

			if (key == "held" || key == "pressed" || key == "released") {
				uint64_t mask = 0;
				if (!ParseUnsigned(value, c_MaxMaskValue, mask)) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " has an out-of-range element bitmask";
					}
					Clear();
					return false;
				}
				const bool ok = key == "held" ? frame.SetHeldMask(mask) : (key == "pressed" ? frame.SetPressedMask(mask) : frame.SetReleasedMask(mask));
				if (!ok) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " could not set element bitmask";
					}
					Clear();
					return false;
				}
			} else if (key == "move" || key == "aim" || key == "cursor" || key == "mdelta") {
				int16_t x = 0;
				int16_t y = 0;
				if (!ParsePair16(value, x, y)) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " has an invalid '" + std::string(key.data(), key.size()) + "' value";
					}
					Clear();
					return false;
				}
				if (key == "move") {
					frame.SetAnalogMoveRaw(x, y);
				} else if (key == "aim") {
					frame.SetAnalogAimRaw(x, y);
				} else if (key == "cursor") {
					frame.SetAnalogCursorRaw(x, y);
				} else {
					frame.SetMouseDeltaRaw(x, y);
				}
			} else if (key == "abs") {
				int32_t x = 0;
				int32_t y = 0;
				if (!ParsePair32(value, x, y)) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " has an invalid 'abs' value";
					}
					Clear();
					return false;
				}
				frame.SetAbsoluteMousePositionRaw(x, y);
			} else if (key == "buttons") {
				uint8_t held = 0;
				uint8_t pressed = 0;
				uint8_t released = 0;
				if (!ParseTripleU8(value, held, pressed, released) || !frame.SetMouseButtonMasks(held, pressed, released)) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " has an invalid 'buttons' value";
					}
					Clear();
					return false;
				}
			} else if (key == "wheel") {
				int64_t wheel = 0;
				if (!ParseSigned(value, std::numeric_limits<int16_t>::min(), std::numeric_limits<int16_t>::max(), wheel)) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " has an invalid 'wheel' value";
					}
					Clear();
					return false;
				}
				frame.SetMouseWheelRaw(static_cast<int16_t>(wheel));
			} else if (key == "mods") {
				uint64_t modifiers = 0;
				if (!ParseUnsigned(value, PlayerInputFrame::c_ModifierMask, modifiers) || !frame.SetModifiers(static_cast<uint8_t>(modifiers))) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " has an invalid 'mods' value";
					}
					Clear();
					return false;
				}
			} else if (key == "device") {
				uint64_t device = 0;
				if (!ParseUnsigned(value, static_cast<uint64_t>(InputDevice::DEVICE_COUNT - 1), device)) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " has an invalid 'device' value";
					}
					Clear();
					return false;
				}
				if (!frame.SetDeviceClass(static_cast<uint8_t>(device))) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " has an invalid 'device' value";
					}
					Clear();
					return false;
				}
			} else if (key == "aimspeed") {
				uint64_t aimSpeed = 0;
				if (!ParseUnsigned(value, std::numeric_limits<uint16_t>::max(), aimSpeed)) {
					if (outError) {
						*outError = "line " + std::to_string(lineNumber) + " has an invalid 'aimspeed' value";
					}
					Clear();
					return false;
				}
				frame.SetDigitalAimSpeedRaw(static_cast<uint16_t>(aimSpeed));
			} else {
				if (outError) {
					*outError = "line " + std::to_string(lineNumber) + " has an unknown key '" + std::string(key.data(), key.size()) + "'";
				}
				Clear();
				return false;
			}
		}
		if (!hasField) {
			if (outError) {
				*outError = "line " + std::to_string(lineNumber) + " has no frame fields";
			}
			Clear();
			return false;
		}

		tickData.Frames[slot] = frame;
		tickData.Present[slot] = true;
		++m_EntryCount;
		if (tick > m_MaxTick) {
			m_MaxTick = tick;
		}
	}

	if (m_FramesByTick.empty()) {
		if (outError) {
			*outError = "script contains no frames";
		}
		return false;
	}
	return true;
}

void InputScript::GetFramesForTick(int64_t tick, std::array<PlayerInputFrame, Players::MaxPlayerCount>& outFrames) const {
	outFrames.fill(PlayerInputFrame());
	const auto iterator = m_FramesByTick.find(tick);
	if (iterator != m_FramesByTick.end()) {
		outFrames = iterator->second.Frames;
	}
}

bool InputScript::GetFrame(int64_t tick, int slot, PlayerInputFrame& outFrame) const {
	outFrame.Reset();
	if (slot < Players::PlayerOne || slot >= Players::MaxPlayerCount) {
		return false;
	}
	const auto iterator = m_FramesByTick.find(tick);
	if (iterator == m_FramesByTick.end() || !iterator->second.Present[slot]) {
		return false;
	}
	outFrame = iterator->second.Frames[slot];
	return true;
}
