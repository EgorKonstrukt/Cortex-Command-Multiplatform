#pragma once

#include "Constants.h"
#include "PlayerInputFrame.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace RTE {

	/// A bounded, line-oriented script of per-tick PlayerInputFrames used by the scripted input driver.
	/// Input scripts are test data: parsing validates file size, line count, token count, key names,
	/// integer ranges, element bitmask bounds, mouse button mask bits and modifier bits, and never
	/// evaluates or executes anything.
	class InputScript {

	public:
		static constexpr size_t c_MaxFileSizeBytes = 8 * 1024 * 1024; //!< Maximum accepted script file size.
		static constexpr size_t c_MaxLineCount = 200000; //!< Maximum accepted raw lines, including blank lines and comments.
		static constexpr size_t c_MaxLineLength = 512; //!< Maximum accepted line length in bytes.
		static constexpr size_t c_MaxTokensPerLine = 32; //!< Maximum whitespace-separated tokens per line.
		static constexpr int64_t c_MaxTick = 10000000; //!< Maximum accepted sim tick number.
		static constexpr uint64_t c_MaxMaskValue = PlayerInputFrame::c_MaskMax; //!< Highest accepted element bitmask.

		/// Loads and parses an input script from a file, enforcing all size and value bounds.
		/// @param path Path of the script file to read.
		/// @param outError Optional string that receives a human-readable parsing error.
		/// @return Whether the script loaded and validated successfully.
		bool LoadFromFile(const std::string& path, std::string* outError = nullptr);

		/// Parses an input script from an in-memory string, enforcing all size and value bounds.
		/// @param text Script contents.
		/// @param outError Optional string that receives a human-readable parsing error.
		/// @return Whether the script parsed and validated successfully.
		bool LoadFromString(std::string_view text, std::string* outError = nullptr);

		/// Clears all parsed frames.
		void Clear();

		/// Gets whether at least one frame has been loaded.
		bool IsLoaded() const { return m_EntryCount > 0; }

		/// Gets the number of loaded per-slot frames.
		size_t GetEntryCount() const { return m_EntryCount; }

		/// Gets the highest tick referenced by the script, or 0 if empty.
		int64_t GetMaxTick() const { return m_MaxTick; }

		/// Fills every slot's frame for a sim tick. Slots without an entry for that tick are zeroed.
		/// @param tick The sim tick (TimerMan sim update count).
		/// @param outFrames Receives the frames for every player slot.
		void GetFramesForTick(int64_t tick, std::array<PlayerInputFrame, Players::MaxPlayerCount>& outFrames) const;

		/// Gets a single slot's frame for a sim tick, or an empty frame if none was defined.
		/// @param tick The sim tick.
		/// @param slot The player slot.
		/// @param outFrame Receives the frame.
		/// @return Whether an explicit entry existed for this tick and slot.
		bool GetFrame(int64_t tick, int slot, PlayerInputFrame& outFrame) const;

	private:
		struct TickData {
			std::array<PlayerInputFrame, Players::MaxPlayerCount> Frames{};
			std::array<bool, Players::MaxPlayerCount> Present{};
		};

		std::map<int64_t, TickData> m_FramesByTick; //!< Parsed frames keyed by sim tick.
		size_t m_EntryCount = 0; //!< Number of per-slot entries.
		int64_t m_MaxTick = 0; //!< Highest referenced tick.
	};
} // namespace RTE
