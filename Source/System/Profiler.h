#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace RTE {

	/// Lightweight hierarchical CPU profiler. Scopes are recorded per thread and aggregated into a shared call tree.
	/// Profiling is off by default; when disabled a scope costs one relaxed atomic load and one branch.
	class Profiler {
	public:
		/// Records one timed region for the lifetime of the object. Nesting builds the call tree, and scopes on
		/// different threads are merged into the same tree by call site.
		class Scope {
		public:
			/// Starts a timed region. Does nothing when profiling is disabled.
			/// @param name Static name of the region. The pointer must outlive the profile session.
			explicit Scope(const char* name);

			/// Ends the timed region and folds its time into the call tree.
			~Scope();

			Scope(const Scope&) = delete;
			Scope& operator=(const Scope&) = delete;

		private:
			uint64_t m_StartTicks = 0; //!< Region start in nanoseconds.
			int m_StackDepth = 0; //!< Depth of this region's frame in the thread-local stack.
			bool m_Active = false; //!< Whether this region is actually recording.
		};

		/// Gets the process-wide profiler instance.
		/// @return A reference to the sole Profiler.
		static Profiler& Instance();

		/// Enables or disables recording. Disabling takes effect for scopes started afterwards.
		/// @param enabled Whether to record scopes.
		void SetEnabled(bool enabled) { m_Enabled.store(enabled, std::memory_order_relaxed); }

		/// Gets whether recording is enabled.
		/// @return Whether scopes are being recorded.
		bool IsEnabled() const { return m_Enabled.load(std::memory_order_relaxed); }

		/// Sets the path of the text report written by WriteReports().
		/// @param reportPath File path, relative to the working directory.
		void SetReportPath(const std::string& reportPath) { m_ReportPath = reportPath; }

		/// Gets the path of the text report written by WriteReports().
		/// @return The report file path.
		const std::string& GetReportPath() const { return m_ReportPath; }

		/// Sets the path of the CSV export written by WriteReports(). An empty path disables the export.
		/// @param csvPath File path, relative to the working directory.
		void SetCsvPath(const std::string& csvPath) { m_CsvPath = csvPath; }

		/// Keeps the duration of one completed frame for percentile statistics.
		/// @param frameTicks Frame duration in nanoseconds.
		void RecordFrame(uint64_t frameTicks);

		/// Writes the aggregated report and the optional CSV export, then leaves the recorded data in place.
		void WriteReports();

		/// Drops all recorded samples and the registered call tree. Only call when no other thread is profiling.
		void Reset();

	private:
		struct Node;

		struct NodeKey {
			const Node* Parent;
			const char* Name;

			bool operator==(const NodeKey& other) const { return Parent == other.Parent && Name == other.Name; }
		};

		struct NodeKeyHash {
			size_t operator()(const NodeKey& key) const;
		};

		struct StackFrame {
			Node* CurrentNode;
			uint64_t StartTicks;
			uint64_t ChildTicks; //!< Time spent in nested scopes, used to derive self time.
		};

		Profiler() = default;
		~Profiler() = default;

		Profiler(const Profiler&) = delete;
		Profiler& operator=(const Profiler&) = delete;

		/// Returns the calling thread's scope stack.
		static std::vector<StackFrame>& GetThreadStack();

		/// Returns the calling thread's cache of call site to node mappings.
		static std::unordered_map<NodeKey, Node*, NodeKeyHash>& GetThreadNodeCache();

		/// Finds or registers the node for one call site.
		/// @param name Static region name.
		/// @param parent Parent node, or nullptr for a root region.
		/// @return The node belonging to this call site.
		Node* GetOrCreateNode(const char* name, Node* parent);

		std::atomic<bool> m_Enabled{false}; //!< Whether new scopes are recorded.
		std::string m_ReportPath = "ProfileReport.txt"; //!< Destination of the text report.
		std::string m_CsvPath; //!< Destination of the CSV export; empty disables it.

		std::mutex m_RegistryMutex; //!< Guards the node registry, which is only touched on first encounter of a call site.
		std::vector<std::unique_ptr<Node>> m_Nodes; //!< Stable storage for all nodes.
		std::unordered_map<NodeKey, Node*, NodeKeyHash> m_Registry; //!< Call site to node mapping.

		std::mutex m_FrameMutex; //!< Guards the frame duration samples.
		std::vector<uint64_t> m_FrameTicks; //!< Duration of every profiled frame in nanoseconds.
	};
} // namespace RTE

// Concatenates two tokens after expanding them, so __COUNTER__ yields a unique variable name.
#define PROFILE_CONCAT_INNER(a, b) a##b
#define PROFILE_CONCAT(a, b) PROFILE_CONCAT_INNER(a, b)

/// Profiles the enclosing scope under the given static name.
#define PROFILE_SCOPE(name) RTE::Profiler::Scope PROFILE_CONCAT(profileScope, __COUNTER__)(name)
