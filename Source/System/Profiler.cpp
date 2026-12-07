#include "Profiler.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <limits>

using namespace RTE;

/// One call site in the aggregated call tree. Nodes are never removed, so pointers stay valid for the whole process.
struct Profiler::Node {
	const char* Name; //!< Static region name.
	Node* Parent; //!< Enclosing call site, or nullptr for a root region.

	std::atomic<uint64_t> TotalTicks{0}; //!< Inclusive time in nanoseconds.
	std::atomic<uint64_t> SelfTicks{0}; //!< Exclusive time in nanoseconds.
	std::atomic<uint64_t> CallCount{0}; //!< Number of recorded calls.
	std::atomic<uint64_t> MinTicks{std::numeric_limits<uint64_t>::max()}; //!< Shortest call in nanoseconds.
	std::atomic<uint64_t> MaxTicks{0}; //!< Longest call in nanoseconds.
};

namespace {
	/// Returns a monotonic timestamp in nanoseconds.
	uint64_t NowTicks() {
		return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}

	/// Formats a nanosecond duration as milliseconds with three decimals.
	std::string FormatMs(uint64_t ticks) {
		char buffer[32];
		std::snprintf(buffer, sizeof(buffer), "%.3f", static_cast<double>(ticks) / 1000000.0);
		return buffer;
	}

	/// Formats a nanosecond duration as microseconds with one decimal.
	std::string FormatUs(uint64_t ticks) {
		char buffer[32];
		std::snprintf(buffer, sizeof(buffer), "%.1f", static_cast<double>(ticks) / 1000.0);
		return buffer;
	}

	/// Returns the given percentile from an unsorted sample set. Copies the input because it reorders it.
	uint64_t Percentile(std::vector<uint64_t> values, double percentile) {
		if (values.empty()) {
			return 0;
		}
		size_t index = std::min(values.size() - 1, static_cast<size_t>(percentile * static_cast<double>(values.size())));
		std::nth_element(values.begin(), values.begin() + index, values.end());
		return values[index];
	}
} // namespace

Profiler& Profiler::Instance() {
	static Profiler instance;
	return instance;
}

std::vector<Profiler::StackFrame>& Profiler::GetThreadStack() {
	static thread_local std::vector<StackFrame> stack;
	return stack;
}

std::unordered_map<Profiler::NodeKey, Profiler::Node*, Profiler::NodeKeyHash>& Profiler::GetThreadNodeCache() {
	static thread_local std::unordered_map<NodeKey, Node*, NodeKeyHash> cache;
	return cache;
}

size_t Profiler::NodeKeyHash::operator()(const NodeKey& key) const {
	size_t hash = std::hash<const void*>{}(key.Parent);
	hash ^= std::hash<const void*>{}(key.Name) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
	return hash;
}

Profiler::Node* Profiler::GetOrCreateNode(const char* name, Node* parent) {
	const NodeKey key{parent, name};

	auto& cache = GetThreadNodeCache();
	if (const auto cached = cache.find(key); cached != cache.end()) {
		return cached->second;
	}

	std::lock_guard<std::mutex> lock(m_RegistryMutex);
	if (const auto registered = m_Registry.find(key); registered != m_Registry.end()) {
		cache.emplace(key, registered->second);
		return registered->second;
	}

	auto node = std::make_unique<Node>();
	node->Name = name;
	node->Parent = parent;

	Node* rawNode = node.get();
	m_Nodes.emplace_back(std::move(node));
	m_Registry.emplace(key, rawNode);
	cache.emplace(key, rawNode);
	return rawNode;
}

Profiler::Scope::Scope(const char* name) {
	Profiler& profiler = Profiler::Instance();
	if (!profiler.IsEnabled()) {
		return;
	}

	std::vector<StackFrame>& stack = GetThreadStack();
	Node* parent = stack.empty() ? nullptr : stack.back().CurrentNode;
	Node* node = profiler.GetOrCreateNode(name, parent);

	m_StartTicks = NowTicks();
	m_StackDepth = static_cast<int>(stack.size());
	stack.push_back(StackFrame{node, m_StartTicks, 0});
	m_Active = true;
}

Profiler::Scope::~Scope() {
	if (!m_Active) {
		return;
	}

	std::vector<StackFrame>& stack = GetThreadStack();
	if (stack.size() <= static_cast<size_t>(m_StackDepth)) {
		return; // The scope outlived its thread's stack frame; drop the sample instead of corrupting the tree.
	}

	const StackFrame frame = stack.back();
	stack.pop_back();

	const uint64_t elapsedTicks = NowTicks() - frame.StartTicks;
	Node* node = frame.CurrentNode;

	node->TotalTicks.fetch_add(elapsedTicks, std::memory_order_relaxed);
	node->SelfTicks.fetch_add(elapsedTicks - frame.ChildTicks, std::memory_order_relaxed);
	node->CallCount.fetch_add(1, std::memory_order_relaxed);

	uint64_t minTicks = node->MinTicks.load(std::memory_order_relaxed);
	while (elapsedTicks < minTicks && !node->MinTicks.compare_exchange_weak(minTicks, elapsedTicks, std::memory_order_relaxed)) {
	}
	uint64_t maxTicks = node->MaxTicks.load(std::memory_order_relaxed);
	while (elapsedTicks > maxTicks && !node->MaxTicks.compare_exchange_weak(maxTicks, elapsedTicks, std::memory_order_relaxed)) {
	}

	if (!stack.empty()) {
		stack.back().ChildTicks += elapsedTicks;
	}
}

void Profiler::RecordFrame(uint64_t frameTicks) {
	std::lock_guard<std::mutex> lock(m_FrameMutex);
	m_FrameTicks.push_back(frameTicks);
}

void Profiler::Reset() {
	for (const std::unique_ptr<Node>& node: m_Nodes) {
		node->TotalTicks.store(0, std::memory_order_relaxed);
		node->SelfTicks.store(0, std::memory_order_relaxed);
		node->CallCount.store(0, std::memory_order_relaxed);
		node->MinTicks.store(std::numeric_limits<uint64_t>::max(), std::memory_order_relaxed);
		node->MaxTicks.store(0, std::memory_order_relaxed);
	}
	std::lock_guard<std::mutex> lock(m_FrameMutex);
	m_FrameTicks.clear();
}

void Profiler::WriteReports() {
	struct NodeSnapshot {
		const char* Name;
		Node* Source;
		Node* Parent;
		uint64_t Total;
		uint64_t SelfTicks;
		uint64_t Calls;
		uint64_t Min;
		uint64_t Max;
	};

	std::vector<NodeSnapshot> snapshots;
	snapshots.reserve(m_Nodes.size());
	for (const std::unique_ptr<Node>& node: m_Nodes) {
		const uint64_t calls = node->CallCount.load(std::memory_order_relaxed);
		const uint64_t minTicks = node->MinTicks.load(std::memory_order_relaxed);
		snapshots.push_back(NodeSnapshot{node->Name, node.get(), node->Parent,
		                                 node->TotalTicks.load(std::memory_order_relaxed),
		                                 node->SelfTicks.load(std::memory_order_relaxed),
		                                 calls,
		                                 calls == 0 ? 0 : minTicks,
		                                 node->MaxTicks.load(std::memory_order_relaxed)});
	}

	// Resolve the full call path of every region so equal names at different call sites stay distinguishable.
	std::unordered_map<const Node*, size_t> indexByNode;
	indexByNode.reserve(snapshots.size());
	for (size_t index = 0; index < snapshots.size(); ++index) {
		indexByNode.emplace(snapshots[index].Source, index);
	}
	std::vector<std::string> paths(snapshots.size());
	for (size_t index = 0; index < snapshots.size(); ++index) {
		std::vector<const char*> names;
		for (size_t current = index;;) {
			names.push_back(snapshots[current].Name);
			if (snapshots[current].Parent == nullptr) {
				break;
			}
			current = indexByNode.at(snapshots[current].Parent);
		}
		std::string path;
		for (auto name = names.rbegin(); name != names.rend(); ++name) {
			if (!path.empty()) {
				path += " > ";
			}
			path += *name;
		}
		paths[index] = std::move(path);
	}

	// Percentages are relative to the widest root region, which is the game loop in a normal run.
	uint64_t rootTotal = 0;
	const char* rootName = "none";
	for (const NodeSnapshot& snapshot: snapshots) {
		if (snapshot.Parent == nullptr && snapshot.Total > rootTotal) {
			rootTotal = snapshot.Total;
			rootName = snapshot.Name;
		}
	}
	if (rootTotal == 0) {
		for (const NodeSnapshot& snapshot: snapshots) {
			rootTotal += snapshot.SelfTicks;
		}
	}

	std::vector<uint64_t> frameTicks;
	{
		std::lock_guard<std::mutex> lock(m_FrameMutex);
		frameTicks = m_FrameTicks;
	}

	// Flat order is shared by the report sections and the CSV export.
	std::vector<size_t> flatOrder(snapshots.size());
	for (size_t index = 0; index < flatOrder.size(); ++index) {
		flatOrder[index] = index;
	}
	std::sort(flatOrder.begin(), flatOrder.end(), [&snapshots](size_t left, size_t right) { return snapshots[left].SelfTicks > snapshots[right].SelfTicks; });

	if (!m_ReportPath.empty()) {
		std::ofstream report(m_ReportPath, std::ios::out | std::ios::trunc);
		if (report.is_open()) {
			report << "Cortex Command CPU profile\n";
			report << "Regions: " << snapshots.size() << ", frames: " << frameTicks.size() << ", percentage base: " << rootName << " (" << FormatMs(rootTotal) << " ms)\n";
			if (!frameTicks.empty()) {
				uint64_t frameSum = 0;
				for (const uint64_t ticks: frameTicks) {
					frameSum += ticks;
				}
				report << "Frame time: avg " << FormatMs(frameSum / frameTicks.size()) << " ms, p50 " << FormatMs(Percentile(frameTicks, 0.50)) << " ms, p95 " << FormatMs(Percentile(frameTicks, 0.95))
				       << " ms, p99 " << FormatMs(Percentile(frameTicks, 0.99)) << " ms, max " << FormatMs(*std::max_element(frameTicks.begin(), frameTicks.end())) << " ms\n";
			}
			report << "Times are wall-clock per thread and aggregated over all threads. Total may overlap across threads.\n\n";

			report << "== Flat profile, by self time ==\n";
			report << std::left << std::setw(64) << "Region" << std::right << std::setw(12) << "Self ms" << std::setw(12) << "Total ms" << std::setw(10) << "Calls" << std::setw(12) << "Avg self us" << std::setw(10) << "%" << "\n";
			for (const size_t index: flatOrder) {
				const NodeSnapshot& snapshot = snapshots[index];
				if (snapshot.Calls == 0) {
					continue;
				}
				report << std::left << std::setw(64) << paths[index] << std::right << std::setw(12) << FormatMs(snapshot.SelfTicks) << std::setw(12) << FormatMs(snapshot.Total) << std::setw(10) << snapshot.Calls << std::setw(12)
				       << FormatUs(snapshot.Calls ? snapshot.SelfTicks / snapshot.Calls : 0) << std::setw(10) << (rootTotal ? 100.0 * static_cast<double>(snapshot.SelfTicks) / static_cast<double>(rootTotal) : 0.0) << "%\n";
			}

			report << "\n== Inclusive time, all regions ==\n";
			report << std::left << std::setw(64) << "Region" << std::right << std::setw(12) << "Total ms" << std::setw(12) << "Self ms" << std::setw(10) << "Calls" << std::setw(12) << "Min us" << std::setw(12) << "Max us" << "\n";
			for (const size_t index: flatOrder) {
				const NodeSnapshot& snapshot = snapshots[index];
				if (snapshot.Calls == 0) {
					continue;
				}
				report << std::left << std::setw(64) << paths[index] << std::right << std::setw(12) << FormatMs(snapshot.Total) << std::setw(12) << FormatMs(snapshot.SelfTicks) << std::setw(10) << snapshot.Calls << std::setw(12) << FormatUs(snapshot.Min) << std::setw(12)
				       << FormatUs(snapshot.Max) << "\n";
			}
		}
	}

	if (!m_CsvPath.empty()) {
		std::ofstream csv(m_CsvPath, std::ios::out | std::ios::trunc);
		if (csv.is_open()) {
			csv << "path,calls,total_ns,self_ns,min_ns,max_ns\n";
			for (const size_t index: flatOrder) {
				const NodeSnapshot& snapshot = snapshots[index];
				if (snapshot.Calls == 0) {
					continue;
				}
				csv << '"' << paths[index] << "\"," << snapshot.Calls << ',' << snapshot.Total << ',' << snapshot.SelfTicks << ',' << snapshot.Min << ',' << snapshot.Max << '\n';
			}
		}
	}
}
