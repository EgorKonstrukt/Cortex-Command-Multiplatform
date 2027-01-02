#include "PathFinder.h"

#include "CameraMan.h"
#include "Material.h"
#include "Scene.h"
#include "SceneMan.h"
#include "SLTerrain.h"
#include "ThreadMan.h"

#include "tracy/Tracy.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <execution>
#include <limits>
#include <unordered_set>

using namespace RTE;

// How high the given agent can jump / jetpack vertically, in metres
thread_local float s_JumpHeight = 0.0F;

// How high the given agent can jump / jetpack vertically, in nodes
thread_local int s_JumpHeightVertical = 0;
thread_local int s_JumpHeightDiagonal = 0;

// What material strength the search is capable of digging through.
// Thread-local because each pathing thread solves its own request with its own agent capabilities.
thread_local float s_DigStrength = 0.0F;

namespace {
	// Reusable flat-array workspace for A*, one per worker thread. Avoids per-solve allocations and hash maps.
	struct PathWorkspace {
		std::vector<float> GScore;
		std::vector<int> Parent;
		std::vector<uint32_t> Stamp;
		std::vector<uint8_t> State; // 1 = open, 2 = closed
		uint32_t Generation = 0;

		struct HeapEntry {
			float F;
			float G;
			int Node;
		};
		std::vector<HeapEntry> Heap;

		void EnsureCapacity(size_t nodeCount) {
			if (Stamp.size() < nodeCount) {
				Stamp.assign(nodeCount, 0);
				GScore.resize(nodeCount);
				Parent.resize(nodeCount);
				State.resize(nodeCount);
				Generation = 0;
			}
		}

		void BeginSolve() {
			++Generation;
			if (Generation == 0) {
				std::fill(Stamp.begin(), Stamp.end(), 0);
				Generation = 1;
			}
			Heap.clear();
		}
	};

	thread_local PathWorkspace s_Workspace;
	thread_local std::vector<int> s_SolvedNodePath;

	// Aggregate runtime statistics exposed by GetDebugStats for the debug overlays.
	std::atomic<uint64_t> s_DbgTotalRequests{0};
	std::atomic<uint64_t> s_DbgCacheHits{0};
	std::atomic<uint64_t> s_DbgSolved{0};
	std::atomic<uint64_t> s_DbgNoSolution{0};
	std::atomic<uint64_t> s_DbgStartEndSame{0};
	std::atomic<uint64_t> s_DbgTimedSolves{0};
	std::atomic<uint64_t> s_DbgTotalSolveNs{0};
	std::atomic<uint64_t> s_DbgMaxSolveNs{0};
	std::atomic<uint64_t> s_DbgLastSolveNs{0};
	std::atomic<int> s_DbgActiveRequests{0};

	inline void HeapPush(std::vector<PathWorkspace::HeapEntry>& heap, const PathWorkspace::HeapEntry& entry) {
		heap.push_back(entry);
		size_t index = heap.size() - 1;
		while (index > 0) {
			const size_t parentIndex = (index - 1) >> 1;
			const PathWorkspace::HeapEntry& parentEntry = heap[parentIndex];
			if (parentEntry.F < entry.F || (parentEntry.F == entry.F && parentEntry.Node <= entry.Node)) {
				break;
			}
			heap[index] = parentEntry;
			index = parentIndex;
		}
		heap[index] = entry;
	}

	inline PathWorkspace::HeapEntry HeapPop(std::vector<PathWorkspace::HeapEntry>& heap) {
		const PathWorkspace::HeapEntry result = heap[0];
		const PathWorkspace::HeapEntry last = heap.back();
		heap.pop_back();
		if (!heap.empty()) {
			const size_t size = heap.size();
			size_t index = 0;
			while (true) {
				const size_t left = (index << 1) + 1;
				if (left >= size) {
					break;
				}
				const size_t right = left + 1;
				size_t smallest = left;
				if (right < size) {
					const PathWorkspace::HeapEntry& leftEntry = heap[left];
					const PathWorkspace::HeapEntry& rightEntry = heap[right];
					if (rightEntry.F < leftEntry.F || (rightEntry.F == leftEntry.F && rightEntry.Node < leftEntry.Node)) {
						smallest = right;
					}
				}
				const PathWorkspace::HeapEntry& smallestEntry = heap[smallest];
				if (last.F < smallestEntry.F || (last.F == smallestEntry.F && last.Node <= smallestEntry.Node)) {
					break;
				}
				heap[index] = smallestEntry;
				index = smallest;
			}
			heap[index] = last;
		}
		return result;
	}
} // namespace

RTE::PathNode::PathNode(const Vector& pos) :
    Pos(pos) {
	const Material* outOfBounds = g_SceneMan.GetMaterialFromID(MaterialColorKeys::g_MaterialOutOfBounds);
	m_Navigable = false;
	for (int i = 0; i < c_MaxAdjacentNodeCount; i++) {
		AdjacentNodes[i] = nullptr;
		AdjacentNodeBlockingMaterials[i] = outOfBounds; // Costs are infinite unless recalculated as otherwise.
	}
}

std::mutex& PathFinder::GetTerrainMaterialAccessMutex() {
	static std::mutex mutex;
	return mutex;
}

PathFinder::PathFinder(int nodeDimension) {
	Clear();
	Create(nodeDimension);
}

PathFinder::~PathFinder() {
	Destroy();
}

void PathFinder::Clear() {
	m_NodeGrid.clear();
	m_NodeDimension = SCENEGRIDSIZE;
	m_Offset = Vector();
	m_CurrentPathingRequests.store(0);
	m_CostRevision.store(0);
	m_PendingNodeUpdates.clear();
	{
		std::lock_guard<std::mutex> lock(m_PathCacheMutex);
		m_PathCache.clear();
	}
}

int PathFinder::Create(int nodeDimension) {
	RTEAssert(g_SceneMan.GetScene(), "Scene doesn't exist or isn't loaded when creating PathFinder!");

	m_NodeDimension = nodeDimension;
	int sceneWidth = g_SceneMan.GetSceneWidth();
	int sceneHeight = g_SceneMan.GetSceneHeight();

	// Make overlapping nodes at seams if necessary, to make sure all scene pixels are covered.
	m_GridWidth = std::ceil(static_cast<float>(sceneWidth) / static_cast<float>(m_NodeDimension));
	m_GridHeight = std::ceil(static_cast<float>(sceneHeight) / static_cast<float>(m_NodeDimension));

	m_WrapsX = g_SceneMan.SceneWrapsX();
	m_WrapsY = g_SceneMan.SceneWrapsY();

	m_Offset = Vector(nodeDimension * 0.5f, 0.0F);

	// Create and assign scene coordinate positions for all nodes.
	Vector nodePos = Vector(static_cast<float>(nodeDimension) / 2.0F, static_cast<float>(nodeDimension) / 2.0F) + m_Offset;
	m_NodeGrid.reserve(m_GridWidth * m_GridHeight);
	for (int y = 0; y < m_GridHeight; ++y) {
		// Make sure no cell centers are off the scene (since they can overlap the far edge of the scene).
		if (nodePos.m_Y >= sceneHeight) {
			nodePos.m_Y = sceneHeight - 1.0F;
		}

		// Start the row over at middle of the leftmost node each new row.
		nodePos.m_X = static_cast<float>(nodeDimension) / 2.0F;

		for (int x = 0; x < m_GridWidth; ++x) {
			// Make sure no cell centers are off the scene (since they can overlap the far edge of the scene).
			if (nodePos.m_X >= sceneWidth) {
				nodePos.m_X = sceneWidth - 1.0F;
			}

			// Add the newly created node to the column.
			// Warning! Emplace back must be used to ensure this is constructed in-place, as otherwise the Up/Right/Down etc references will be incorrect.
			m_NodeGrid.emplace_back(nodePos);

			nodePos.m_X += static_cast<float>(nodeDimension);
		}

		nodePos.m_Y += static_cast<float>(nodeDimension);
	}

	// Assign all the adjacent nodes on each node. GetPathNodeAtGridCoords handles Scene wrapping.
	for (int x = 0; x < m_GridWidth; ++x) {
		for (int y = 0; y < m_GridHeight; ++y) {
			PathNode& node = *GetPathNodeAtGridCoords(x, y);

			node.Up = GetPathNodeAtGridCoords(x, y - 1);
			node.Right = GetPathNodeAtGridCoords(x + 1, y);
			node.Down = GetPathNodeAtGridCoords(x, y + 1);
			node.Left = GetPathNodeAtGridCoords(x - 1, y);
			node.UpRight = GetPathNodeAtGridCoords(x + 1, y - 1);
			node.RightDown = GetPathNodeAtGridCoords(x + 1, y + 1);
			node.DownLeft = GetPathNodeAtGridCoords(x - 1, y + 1);
			node.LeftUp = GetPathNodeAtGridCoords(x - 1, y - 1);
		}
	}

	RecalculateAllCosts();

	return 0;
}

void PathFinder::Destroy() {
	Clear();
}

int PathFinder::CalculatePath(Vector start, Vector end, std::list<Vector>& pathResult, float& totalCostResult, float jumpHeight, float digStrength) {
	ZoneScoped;
	s_DbgTotalRequests.fetch_add(1, std::memory_order_relaxed);

	// Make sure start and end are within scene bounds.
	g_SceneMan.ForceBounds(start);
	g_SceneMan.ForceBounds(end);

	// Clear out the results if it happens to contain anything
	pathResult.clear();

	// Actors capable of jumping/jetpacking can jump upwards.
	s_JumpHeight = jumpHeight;

	// How high up we can jump from this node.
	if (jumpHeight == FLT_MAX) {
		// Probably quite high.
		s_JumpHeightVertical = INT_MAX;
		s_JumpHeightDiagonal = INT_MAX;
	} else {
		// Always allow at least a one-cell upward step so non-jumping actors can traverse single-tile steps and ramps.
		// Climbing beyond one cell is still limited by the actual jump reach. The pre-existing jumpHeight unit conversion
		// assumptions are intentionally left unchanged here rather than refactored.
		s_JumpHeightVertical = std::max(1, static_cast<int>(jumpHeight / (m_NodeDimension * c_MPP)));
		s_JumpHeightDiagonal = std::max(1, static_cast<int>((jumpHeight * 0.7F) / (m_NodeDimension * c_MPP)));
	}

	// Actors capable of digging can use s_DigStrength to modify the node adjacency cost.
	s_DigStrength = digStrength;

	// Convert from absolute scene pixel coordinates to the closest valid path nodes. Snapping to the nearest node whose center is in
	// passable material prevents positions near cell borders (e.g. in a narrow doorway) from snapping into a wall alcove.
	PathNode* startNode = FindClosestNodeToPosition(start);
	PathNode* endNode = FindClosestNodeToPosition(end);

	const int resultNoSolution = micropather::MicroPather::NO_SOLUTION;
	int result = resultNoSolution;
	totalCostResult = std::numeric_limits<float>::max();

	if (!startNode || !endNode || !startNode->m_Navigable || !endNode->m_Navigable) {
		s_DbgNoSolution.fetch_add(1, std::memory_order_relaxed);
		return result;
	}

	const int startNodeId = static_cast<int>(startNode - m_NodeGrid.data());
	const int endNodeId = static_cast<int>(endNode - m_NodeGrid.data());

	if (startNodeId == endNodeId) {
		s_DbgStartEndSame.fetch_add(1, std::memory_order_relaxed);
		totalCostResult = 0.0F;
		pathResult.push_back(start);
		// Even when both positions snap to the same path node they can still be up to a cell apart; keep the exact destination as a
		// waypoint so AI moving to nearby targets/items does not receive an empty path and stand around waiting for a new one.
		if (start != end) {
			pathResult.push_back(end);
		}
		return micropather::MicroPather::START_END_SAME;
	}

	auto buildResultPath = [this, &pathResult, &start, &end, startNode, endNode](const std::vector<int>& nodePath, int status) {
		pathResult.clear();
		if (status == micropather::MicroPather::NO_SOLUTION) {
			return;
		}
		pathResult.push_back(start);
		if (status == micropather::MicroPather::SOLVED && nodePath.size() > 1) {
			std::vector<Vector> centers;
			centers.reserve(nodePath.size());
			auto addCenter = [&centers](const Vector& centerPos) {
				if (centers.empty() || centers.back() != centerPos) {
					centers.push_back(centerPos);
				}
			};

			for (size_t i = 1; i + 1 < nodePath.size(); ++i) {
				addCenter(m_NodeGrid[nodePath[i]].Pos);
			}

			// Collapse straight horizontal runs so actors walk across floors and corridors without a waypoint every grid cell.
			std::vector<Vector> compactCenters;
			compactCenters.reserve(centers.size());
			for (size_t i = 0; i < centers.size(); ++i) {
				if (i > 0 && i + 1 < centers.size() && centers[i - 1].m_Y == centers[i].m_Y && centers[i].m_Y == centers[i + 1].m_Y) {
					const bool increasing = centers[i - 1].m_X < centers[i].m_X && centers[i].m_X < centers[i + 1].m_X;
					const bool decreasing = centers[i - 1].m_X > centers[i].m_X && centers[i].m_X > centers[i + 1].m_X;
					if (increasing || decreasing) {
						continue;
					}
				}
				compactCenters.push_back(centers[i]);
			}

			for (const Vector& center: compactCenters) {
				if (center != end) {
					pathResult.push_back(center);
				}
			}
			if (compactCenters.empty() || compactCenters.back() != end) {
				pathResult.push_back(end);
			}
		} else if (startNode != endNode) {
			pathResult.push_back(end);
		}
	};

	const bool isFlying = jumpHeight == FLT_MAX;
	PathCacheKey cacheKey;
	cacheKey.StartNode = startNodeId;
	cacheKey.EndNode = endNodeId;
	cacheKey.JumpVertical = s_JumpHeightVertical;
	cacheKey.JumpDiagonal = s_JumpHeightDiagonal;
	cacheKey.Flying = isFlying;
	std::memcpy(&cacheKey.DigStrengthBits, &digStrength, sizeof(uint32_t));

	const uint64_t revision = m_CostRevision.load(std::memory_order_acquire);

	{
		std::lock_guard<std::mutex> lock(m_PathCacheMutex);
		auto cachedIt = m_PathCache.find(cacheKey);
		if (cachedIt != m_PathCache.end() && cachedIt->second.Revision == revision) {
			const PathCacheEntry& entry = cachedIt->second;
			result = entry.Status;
			totalCostResult = entry.TotalCost;
			buildResultPath(entry.NodePath, result);
			s_DbgCacheHits.fetch_add(1, std::memory_order_relaxed);
			if (result == micropather::MicroPather::SOLVED) {
				s_DbgSolved.fetch_add(1, std::memory_order_relaxed);
			} else if (result == micropather::MicroPather::NO_SOLUTION) {
				s_DbgNoSolution.fetch_add(1, std::memory_order_relaxed);
			} else if (result == micropather::MicroPather::START_END_SAME) {
				s_DbgStartEndSame.fetch_add(1, std::memory_order_relaxed);
			}
			return result;
		}
	}

	std::vector<int>& nodePath = s_SolvedNodePath;
	nodePath.clear();
	const auto solveStart = std::chrono::steady_clock::now();
	result = SolvePath(startNodeId, endNodeId, totalCostResult, nodePath);
	const uint64_t solveNs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - solveStart).count());
	s_DbgTimedSolves.fetch_add(1, std::memory_order_relaxed);
	s_DbgTotalSolveNs.fetch_add(solveNs, std::memory_order_relaxed);
	s_DbgLastSolveNs.store(solveNs, std::memory_order_relaxed);
	uint64_t previousMax = s_DbgMaxSolveNs.load(std::memory_order_relaxed);
	while (solveNs > previousMax && !s_DbgMaxSolveNs.compare_exchange_weak(previousMax, solveNs, std::memory_order_relaxed)) {
	}
	if (result == micropather::MicroPather::SOLVED) {
		s_DbgSolved.fetch_add(1, std::memory_order_relaxed);
	} else if (result == micropather::MicroPather::NO_SOLUTION) {
		s_DbgNoSolution.fetch_add(1, std::memory_order_relaxed);
	}
	buildResultPath(nodePath, result);

	{
		std::lock_guard<std::mutex> lock(m_PathCacheMutex);
		if (m_PathCache.size() >= 2048) {
			m_PathCache.clear();
		}
		PathCacheEntry entry;
		entry.Revision = revision;
		entry.Status = result;
		entry.TotalCost = totalCostResult;
		entry.NodePath = nodePath;
		m_PathCache.insert_or_assign(cacheKey, std::move(entry));
	}
	return result;
}

int PathFinder::SolvePath(int startNodeId, int endNodeId, float& totalCostResult, std::vector<int>& nodePath) const {
	if (startNodeId == endNodeId) {
		totalCostResult = 0.0F;
		nodePath.assign(1, startNodeId);
		return micropather::MicroPather::START_END_SAME;
	}

	PathWorkspace& workspace = s_Workspace;
	workspace.EnsureCapacity(m_NodeGrid.size());
	workspace.BeginSolve();

	const uint32_t generation = workspace.Generation;
	const bool blockUndiggableMaterials = s_JumpHeight != FLT_MAX;
	const float digStrength = s_DigStrength;
	const PathNode* nodes = m_NodeGrid.data();

	auto isEdgePassable = [blockUndiggableMaterials, digStrength](const Material* material) {
		if (!material) {
			return false;
		}
		if (!blockUndiggableMaterials) {
			// Flying path requests treat all materials as passable.
			return true;
		}
		const int index = material->GetIndex();
		if (index == MaterialColorKeys::g_MaterialAir) {
			return true;
		}
		if (index == MaterialColorKeys::g_MaterialDoor) {
			// The requesting team's own doors are temporarily erased from the material layer while its pathfinder graph is
			// built/updated (Scene::ResetPathFinding and Scene::UpdatePathFinding). Any door material left in this graph
			// belongs to another team (or is neutral) and must not be assumed open, so block it rather than routing paths
			// through locked doors.
			return false;
		}
		return material->GetIntegrity() <= digStrength;
	};
	auto materialCost = [digStrength](const Material* material) {
		float strength = material->GetIntegrity();
		// Doors remaining in the graph are blocked by isEdgePassable; flying requests still pass over them, so keep
		// their original cheap transition cost instead of multiplying them like impassable terrain.
		if (strength > digStrength && material->GetIndex() != MaterialColorKeys::g_MaterialDoor) {
			strength *= 1000.0F;
		}
		return strength;
	};
	auto canMoveTo = [&isEdgePassable](const PathNode* target, const Material* material) {
		return target != nullptr && target->m_Navigable && material != nullptr && isEdgePassable(material);
	};
	auto canTakeDiagonal = [&isEdgePassable](const Material* firstSideMaterial, const Material* secondSideMaterial) {
		const bool firstBlocked = firstSideMaterial && !isEdgePassable(firstSideMaterial);
		const bool secondBlocked = secondSideMaterial && !isEdgePassable(secondSideMaterial);
		return !(firstBlocked && secondBlocked);
	};

	const Vector endPos = nodes[endNodeId].Pos;
	const float inverseNodeDimension = 1.0F / static_cast<float>(m_NodeDimension);
	const float wrappedSceneWidth = static_cast<float>(m_GridWidth * m_NodeDimension);
	const float wrappedSceneHeight = static_cast<float>(m_GridHeight * m_NodeDimension);
	const bool wrapsX = m_WrapsX;
	const bool wrapsY = m_WrapsY;

	// Octile distance heuristic, matching the minimum edge costs (1.0 cardinal / 1.4 diagonal), so it is admissible.
	auto heuristic = [&endPos, inverseNodeDimension, wrappedSceneWidth, wrappedSceneHeight, wrapsX, wrapsY](const Vector& pos) -> float {
		float deltaX = std::fabs(pos.m_X - endPos.m_X) * inverseNodeDimension;
		if (wrapsX && deltaX > wrappedSceneWidth * inverseNodeDimension * 0.5F) {
			deltaX = wrappedSceneWidth * inverseNodeDimension - deltaX;
		}
		float deltaY = std::fabs(pos.m_Y - endPos.m_Y) * inverseNodeDimension;
		if (wrapsY && deltaY > wrappedSceneHeight * inverseNodeDimension * 0.5F) {
			deltaY = wrappedSceneHeight * inverseNodeDimension - deltaY;
		}
		const float minDelta = deltaX < deltaY ? deltaX : deltaY;
		const float maxDelta = deltaX < deltaY ? deltaY : deltaX;
		return maxDelta + (0.4F * minDelta);
	};

	workspace.Stamp[startNodeId] = generation;
	workspace.State[startNodeId] = 1;
	workspace.GScore[startNodeId] = 0.0F;
	workspace.Parent[startNodeId] = -1;
	HeapPush(workspace.Heap, {heuristic(nodes[startNodeId].Pos), 0.0F, startNodeId});

	const float diagonalCost = 1.4F;
	const float extraUpCost = 1.0F;

	while (!workspace.Heap.empty()) {
		const PathWorkspace::HeapEntry current = HeapPop(workspace.Heap);
		const int currentId = current.Node;
		if (workspace.Stamp[currentId] != generation || workspace.State[currentId] == 2 || current.G != workspace.GScore[currentId]) {
			continue;
		}

		if (currentId == endNodeId) {
			nodePath.clear();
			int nodeId = endNodeId;
			while (true) {
				nodePath.push_back(nodeId);
				if (nodeId == startNodeId) {
					break;
				}
				nodeId = workspace.Parent[nodeId];
			}
			std::reverse(nodePath.begin(), nodePath.end());
			totalCostResult = current.G;
			return micropather::MicroPather::SOLVED;
		}

		workspace.State[currentId] = 2;
		const float currentG = current.G;
		const PathNode& node = nodes[currentId];

		auto relax = [&](const PathNode* target, float stepCost) {
			if (!target) {
				return;
			}
			const int targetId = static_cast<int>(target - nodes);
			const float newG = currentG + stepCost;
			if (workspace.Stamp[targetId] != generation) {
				workspace.Stamp[targetId] = generation;
				workspace.State[targetId] = 1;
				workspace.GScore[targetId] = newG;
				workspace.Parent[targetId] = currentId;
				HeapPush(workspace.Heap, {newG + heuristic(target->Pos), newG, targetId});
			} else if (newG < workspace.GScore[targetId]) {
				workspace.GScore[targetId] = newG;
				workspace.Parent[targetId] = currentId;
				workspace.State[targetId] = 1;
				HeapPush(workspace.Heap, {newG + heuristic(target->Pos), newG, targetId});
			}
		};

		const bool isInNoGrav = g_SceneMan.IsPointInNoGravArea(node.Pos);
		const bool allowDiagonal = !isInNoGrav;

		if (canMoveTo(node.Down, node.DownMaterial)) {
			relax(node.Down, 1.0F + materialCost(node.DownMaterial));
		}
		if (allowDiagonal && canMoveTo(node.RightDown, node.RightDownMaterial) && canTakeDiagonal(node.RightMaterial, node.DownMaterial)) {
			relax(node.RightDown, diagonalCost + (materialCost(node.RightDownMaterial) * diagonalCost));
		}
		if (allowDiagonal && canMoveTo(node.DownLeft, node.DownLeftMaterial) && canTakeDiagonal(node.DownMaterial, node.LeftMaterial)) {
			relax(node.DownLeft, diagonalCost + (materialCost(node.DownLeftMaterial) * diagonalCost));
		}

		const bool onSolidGround = s_JumpHeight == FLT_MAX || (node.Down != nullptr && node.DownMaterial != nullptr && node.DownMaterial->GetIndex() != MaterialColorKeys::g_MaterialAir);
		if (isInNoGrav || onSolidGround) {
			// We can only go straight left or right if we're on solid ground, otherwise we need to go downwards
			if (canMoveTo(node.Left, node.LeftMaterial)) {
				relax(node.Left, 1.0F + materialCost(node.LeftMaterial));
			}
			if (canMoveTo(node.Right, node.RightMaterial)) {
				relax(node.Right, 1.0F + materialCost(node.RightMaterial));
			}

			if (s_JumpHeight < FLT_MAX) {
				// Jumping vertically. Digging is gated by isEdgePassable so the request's real s_DigStrength is honored.
				const PathNode* jumpNode = &node;
				float totalCost = 0.0F;
				for (int i = 0; i < s_JumpHeightVertical; ++i) {
					if (jumpNode->Up == nullptr || !jumpNode->Up->m_Navigable || !isEdgePassable(jumpNode->UpMaterial)) {
						break;
					}
					const float f = i + 2;
					const float extraJumpCost = f * 0.5F;
					totalCost += 1.0F + extraUpCost + extraJumpCost + (materialCost(jumpNode->UpMaterial) * 3.0F);
					relax(jumpNode->Up, totalCost);
					jumpNode = jumpNode->Up;
				}

				// Jumping diagonally, limited to the same jump reach as vertical jumps (at least one cell), so arbitrary climbing is not allowed.
				if (allowDiagonal) {
					const PathNode* jumpNodeDiag = &node;
					float totalDiagonalCost = 0.0F;
					for (int i = 0; i < s_JumpHeightDiagonal; ++i) {
						if (jumpNodeDiag->UpRight == nullptr || !jumpNodeDiag->UpRight->m_Navigable || !isEdgePassable(jumpNodeDiag->UpRightMaterial) || !canTakeDiagonal(jumpNodeDiag->RightMaterial, jumpNodeDiag->UpMaterial)) {
							break;
						}
						const float f = i + 2;
						const float extraJumpCost = f * 0.5F;
						totalDiagonalCost += diagonalCost + (extraUpCost * diagonalCost) + (extraJumpCost * diagonalCost) + (materialCost(jumpNodeDiag->UpRightMaterial) * diagonalCost * 3.0F);
						relax(jumpNodeDiag->UpRight, totalDiagonalCost);
						jumpNodeDiag = jumpNodeDiag->UpRight;
					}

					jumpNodeDiag = &node;
					totalDiagonalCost = 0.0F;
					for (int i = 0; i < s_JumpHeightDiagonal; ++i) {
						if (jumpNodeDiag->LeftUp == nullptr || !jumpNodeDiag->LeftUp->m_Navigable || !isEdgePassable(jumpNodeDiag->LeftUpMaterial) || !canTakeDiagonal(jumpNodeDiag->LeftMaterial, jumpNodeDiag->UpMaterial)) {
							break;
						}
						const float f = i + 2;
						const float extraJumpCost = f * 0.5F;
						totalDiagonalCost += diagonalCost + (extraUpCost * diagonalCost) + (extraJumpCost * diagonalCost) + (materialCost(jumpNodeDiag->LeftUpMaterial) * diagonalCost * 3.0F);
						relax(jumpNodeDiag->LeftUp, totalDiagonalCost);
						jumpNodeDiag = jumpNodeDiag->LeftUp;
					}
				}
			} else {
				// Flying actors can move upward freely, including diagonally.
				if (canMoveTo(node.Up, node.UpMaterial)) {
					relax(node.Up, 1.0F + extraUpCost + (materialCost(node.UpMaterial) * 3.0F));
				}
				if (allowDiagonal && canMoveTo(node.UpRight, node.UpRightMaterial) && canTakeDiagonal(node.RightMaterial, node.UpMaterial)) {
					relax(node.UpRight, diagonalCost * (1.0F + extraUpCost) + (materialCost(node.UpRightMaterial) * diagonalCost * 3.0F));
				}
				if (allowDiagonal && canMoveTo(node.LeftUp, node.LeftUpMaterial) && canTakeDiagonal(node.LeftMaterial, node.UpMaterial)) {
					relax(node.LeftUp, diagonalCost * (1.0F + extraUpCost) + (materialCost(node.LeftUpMaterial) * diagonalCost * 3.0F));
				}
			}
		}
	}

	nodePath.clear();
	totalCostResult = std::numeric_limits<float>::max();
	return micropather::MicroPather::NO_SOLUTION;
}

std::shared_ptr<volatile PathRequest> PathFinder::CalculatePathAsync(Vector start, Vector end, float jumpHeight, float digStrength, PathCompleteCallback callback) {
	std::shared_ptr<volatile PathRequest> pathRequest = std::make_shared<PathRequest>();

	const_cast<Vector&>(pathRequest->startPos) = start;
	const_cast<Vector&>(pathRequest->targetPos) = end;

	// The request counts as active from when it gets queued up until it has been marked as complete,
	// so that whatever waits for the requests to be done doesn't miss the ones that haven't been started on yet, or that aren't marked as complete yet.
	++m_CurrentPathingRequests;
	s_DbgActiveRequests.fetch_add(1, std::memory_order_relaxed);

	g_ThreadMan.GetBackgroundThreadPool().push_task(
	    [this, start, end, jumpHeight, digStrength, callback](std::shared_ptr<volatile PathRequest> volRequest) {
		    // Cast away the volatile-ness - only matters outside (and complicates the API otherwise)
		    PathRequest& request = const_cast<PathRequest&>(*volRequest);

		    int status = this->CalculatePath(start, end, request.path, request.totalCost, jumpHeight, digStrength);

		    request.status = status;
		    request.pathLength = status == micropather::MicroPather::NO_SOLUTION ? -1.0F : static_cast<float>(request.path.size());

		    if (callback) {
			    callback(volRequest);
		    }

		    // Have to set to complete after the callback, so anything that blocks on it knows that the callback will have been called by now
		    // This has the awkward side-effect that the complete flag is actually false during the callback - but that's fine, if it's called we know it's complete anyways
		    request.complete = true;

		    --m_CurrentPathingRequests;
		    s_DbgActiveRequests.fetch_sub(1, std::memory_order_relaxed);
	    },
	    pathRequest);

	return pathRequest;
}

void PathFinder::RecalculateAllCosts() {
	RTEAssert(g_SceneMan.GetScene(), "Scene doesn't exist or isn't loaded when recalculating PathFinder!");

	// Wait until all path requests are complete. Callers holding GetTerrainMaterialAccessMutex() must ensure no requests
	// are active first, or a worker blocked in FindClosestNodeToPosition would deadlock with this wait.
	while (m_CurrentPathingRequests.load() != 0) {};

	// A full recalculation covers every node, so any previously deferred partial updates are obsolete.
	m_PendingNodeUpdates.clear();

	// I hate this copy, but fuck it.
	std::vector<int> pathNodesIdsVec;
	pathNodesIdsVec.reserve(m_NodeGrid.size());
	for (size_t i = 0; i < m_NodeGrid.size(); ++i) {
		pathNodesIdsVec.push_back(i);
	}

	UpdateNodeList(pathNodesIdsVec);
}

std::vector<int> PathFinder::RecalculateAreaCosts(std::deque<Box>& boxList, size_t nodeUpdateLimit) {
	ZoneScoped;

	std::unordered_set<int> nodeIDsToUpdate;

	while (!boxList.empty()) {
		std::vector<int> nodesInside = GetNodeIdsInBox(boxList.front());
		for (int nodeId: nodesInside) {
			nodeIDsToUpdate.insert(nodeId);
		}

		boxList.pop_front();
		if (nodeIDsToUpdate.size() > nodeUpdateLimit) {
			break;
		}
	}

	// Note - This copy is necessary because std::for_each with parallel execution doesn't appear to work with std::unordered_set -
	// Using it will cause nodes to randomly fail to update. This should be rechecked when the codebase upgrades to C++20,
	// and then UpdateNodeList can be refactored to take a pair of iterators instead of a vector.
	std::vector<int> nodeVec(nodeIDsToUpdate.begin(), nodeIDsToUpdate.end());

	// If no PathNode costs were changed, clear the set of IDs to update, so it's empty when it's returned.
	if (!UpdateNodeList(nodeVec)) {
		nodeVec.clear();
	}

	return nodeVec;
}

bool PathFinder::PositionsAreTheSamePathNode(const Vector& pos1, const Vector& pos2) const {
	const int startNodeX = std::clamp(static_cast<int>(std::floor(pos1.m_X / static_cast<float>(m_NodeDimension))), 0, m_GridWidth - 1);
	const int startNodeY = std::clamp(static_cast<int>(std::floor(pos1.m_Y / static_cast<float>(m_NodeDimension))), 0, m_GridHeight - 1);
	const int endNodeX = std::clamp(static_cast<int>(std::floor(pos2.m_X / static_cast<float>(m_NodeDimension))), 0, m_GridWidth - 1);
	const int endNodeY = std::clamp(static_cast<int>(std::floor(pos2.m_Y / static_cast<float>(m_NodeDimension))), 0, m_GridHeight - 1);
	return startNodeX == endNodeX && startNodeY == endNodeY;
}

bool PathFinder::NodeIsOnSolidGround(const PathNode& node) const {
	if (s_JumpHeight == FLT_MAX) {
		return true;
	}
	// Any non-air material can support an actor, including weak surface layers such as vegetation, snow, or bloodstains.
	return node.Down != nullptr && node.DownMaterial != nullptr && node.DownMaterial->GetIndex() != MaterialColorKeys::g_MaterialAir;
}

bool PathFinder::IsMaterialPassable(const Material& material) const {
	const int index = material.GetIndex();
	if (index == MaterialColorKeys::g_MaterialDoor) {
		// Door material must not disqualify a node center when snapping: own-team doors are erased only while building
		// that team's graph, and actors standing in doorways still need to snap to their node. SolvePath keeps remaining
		// door edges blocked separately.
		return true;
	}
	return index == MaterialColorKeys::g_MaterialAir || material.GetIntegrity() <= s_DigStrength;
}

RTE::PathNode* PathFinder::FindClosestNodeToPosition(const Vector& pos) const {
	std::lock_guard<std::mutex> terrainMaterialLock(GetTerrainMaterialAccessMutex());
	const int cellX = std::clamp(static_cast<int>(std::floor(pos.m_X / static_cast<float>(m_NodeDimension))), 0, m_GridWidth - 1);
	const int cellY = std::clamp(static_cast<int>(std::floor(pos.m_Y / static_cast<float>(m_NodeDimension))), 0, m_GridHeight - 1);

	auto getNode = [this](int x, int y) -> RTE::PathNode* {
		return const_cast<PathFinder*>(this)->GetPathNodeAtGridCoords(x, y);
	};
	auto isNodeCenterPassable = [this](const RTE::PathNode& node) {
		const int materialPixel = g_SceneMan.GetTerrain()->GetMaterialPixel(node.Pos.GetFloorIntX(), node.Pos.GetFloorIntY());
		const Material* material = g_SceneMan.GetMaterialFromID(materialPixel);
		return material && IsMaterialPassable(*material);
	};

	// Fast path: the node in the position's own cell is usable. This is the common case for actors standing in the open.
	PathNode* primary = getNode(cellX, cellY);
	if (primary && primary->m_Navigable && isNodeCenterPassable(*primary)) {
		return primary;
	}

	PathNode* closestPassableNode = nullptr;
	float closestPassableDistSqr = std::numeric_limits<float>::max();
	PathNode* closestNode = primary;
	float closestDistSqr = primary ? g_SceneMan.ShortestDistance(pos, primary->Pos).GetSqrMagnitude() : std::numeric_limits<float>::max();

	// Search the surrounding rings so positions near cell borders are not snapped to a node whose center is inside a wall.
	for (int searchRadius = 1; searchRadius <= 2 && closestPassableNode == nullptr; ++searchRadius) {
		for (int offsetY = -searchRadius; offsetY <= searchRadius; ++offsetY) {
			for (int offsetX = -searchRadius; offsetX <= searchRadius; ++offsetX) {
				if (std::abs(offsetX) != searchRadius && std::abs(offsetY) != searchRadius) {
					continue;
				}
				PathNode* node = getNode(cellX + offsetX, cellY + offsetY);
				if (!node || !node->m_Navigable) {
					continue;
				}
				const float distSqr = g_SceneMan.ShortestDistance(pos, node->Pos).GetSqrMagnitude();
				if (distSqr < closestDistSqr) {
					closestNode = node;
					closestDistSqr = distSqr;
				}
				if (distSqr < closestPassableDistSqr && isNodeCenterPassable(*node)) {
					closestPassableNode = node;
					closestPassableDistSqr = distSqr;
				}
			}
		}
	}

	return closestPassableNode ? closestPassableNode : closestNode;
}

const Material* PathFinder::StrongestMaterialAlongLine(const Vector& start, const Vector& end) const {
	return g_SceneMan.CastMaxStrengthRayMaterial(start, end, 0, MaterialColorKeys::g_MaterialAir);
}

bool PathFinder::UpdateNodeCosts(PathNode* node) const {
	if (!node) {
		return false;
	}

	std::array<const Material*, PathNode::c_MaxAdjacentNodeCount> oldMaterials = node->AdjacentNodeBlockingMaterials;

	auto getStrongerMaterial = [](const Material* first, const Material* second) {
		return first->GetIntegrity() > second->GetIntegrity() ? first : second;
	};

	// Look at each existing adjacent node and calculate the cost for each. Start and end are offset to cover more terrain.
	// Note that we only calculate transitions to one side (down and right), because for the other side we can pull our up-and-left transition data from the other node's down-and-right.
	if (node->Right) {
		Vector offset(0.0F, 3.0F);
		node->RightMaterial = getStrongerMaterial(StrongestMaterialAlongLine(node->Pos - offset, node->Right->Pos - offset), StrongestMaterialAlongLine(node->Pos + offset, node->Right->Pos + offset));
	}

	if (node->Down) {
		Vector offset(3.0F, 0.0F);
		node->DownMaterial = getStrongerMaterial(StrongestMaterialAlongLine(node->Pos - offset, node->Down->Pos - offset), StrongestMaterialAlongLine(node->Pos + offset, node->Down->Pos + offset));
	}

	if (node->UpRight) {
		Vector offset(2.0F, 2.0F);
		node->UpRightMaterial = getStrongerMaterial(StrongestMaterialAlongLine(node->Pos - offset, node->UpRight->Pos - offset), StrongestMaterialAlongLine(node->Pos + offset, node->UpRight->Pos + offset));
	}

	if (node->RightDown) {
		Vector offset(2.0F, -2.0F);
		node->RightDownMaterial = getStrongerMaterial(StrongestMaterialAlongLine(node->Pos - offset, node->RightDown->Pos - offset), StrongestMaterialAlongLine(node->Pos + offset, node->RightDown->Pos + offset));
	}

	for (int i = 0; i < PathNode::c_MaxAdjacentNodeCount; ++i) {
		const Material* oldMat = oldMaterials[i];
		const Material* newMat = node->AdjacentNodeBlockingMaterials[i];

		// Check if the material strength is more than our delta, or if a door has appeared/disappeared (doors are blocked and must invalidate the graph).
		float delta = std::abs(oldMat->GetIntegrity() - newMat->GetIntegrity());
		bool doorChanged = oldMat != newMat && (oldMat->GetIndex() == MaterialColorKeys::g_MaterialDoor || newMat->GetIndex() == MaterialColorKeys::g_MaterialDoor);
		if (delta > c_NodeCostChangeEpsilon || doorChanged) {
			return true;
		}
	}

	// None of the updates was past our epsilon, so ignore it and pretend it never happened.
	node->AdjacentNodeBlockingMaterials = oldMaterials;
	return false;
}

std::vector<int> PathFinder::GetNodeIdsInBox(Box box) {
	std::vector<int> result;

	box.Unflip();

	// Get the extents of the box's potential influence on PathNodes and their connecting edges.
	int firstX = static_cast<int>(std::floor((box.m_Corner.m_X / static_cast<float>(m_NodeDimension)) + 0.5F) - 1);
	int lastX = static_cast<int>(std::floor(((box.m_Corner.m_X + box.m_Width) / static_cast<float>(m_NodeDimension)) + 0.5F) + 1);
	int firstY = static_cast<int>(std::floor((box.m_Corner.m_Y / static_cast<float>(m_NodeDimension)) + 0.5F) - 1);
	int lastY = static_cast<int>(std::floor(((box.m_Corner.m_Y + box.m_Height) / static_cast<float>(m_NodeDimension)) + 0.5F) + 1);

	// Only iterate through the grid where the box overlaps any edges.
	for (int nodeX = firstX; nodeX <= lastX; ++nodeX) {
		for (int nodeY = firstY; nodeY <= lastY; ++nodeY) {
			int nodeId = ConvertCoordsToNodeId(nodeX, nodeY);
			if (nodeId != -1) {
				result.push_back(nodeId);
			}
		}
	}

	return result;
}

float PathFinder::GetNodeAverageTransitionCost(const PathNode& node) const {
	float totalCostOfAdjacentNodes = 0.0F;
	int count = 0;
	for (const Material* material: node.AdjacentNodeBlockingMaterials) {
		// Don't use node transition cost, because we don't care about digging.
		float cost = material->GetIntegrity();
		if (cost < std::numeric_limits<float>::max()) {
			totalCostOfAdjacentNodes += cost;
			count++;
		}
	}

	return totalCostOfAdjacentNodes / std::max(static_cast<float>(count), 1.0F);
}

bool PathFinder::UpdateNodeList(const std::vector<int>& nodeVec) {
	ZoneScoped;
	if (nodeVec.empty()) {
		return false;
	}

	constexpr size_t c_ParallelThreshold = 512;
	bool anyChange = false;

	// Update all the costs going out from each node. Only use the parallel algorithms for large batches; for the small incremental
	// updates done during play the thread dispatch overhead would dominate the actual work.
	if (nodeVec.size() >= c_ParallelThreshold) {
		std::atomic<bool> anyChangeAtomic = false;
		std::for_each(
		    std::execution::par_unseq,
		    nodeVec.begin(),
		    nodeVec.end(),
		    [this, &anyChangeAtomic](int nodeId) {
			    if (UpdateNodeCosts(&m_NodeGrid[nodeId])) {
				    anyChangeAtomic.store(true, std::memory_order_relaxed);
			    }
		    });
		anyChange = anyChangeAtomic.load(std::memory_order_relaxed);
	} else {
		for (int nodeId: nodeVec) {
			if (UpdateNodeCosts(&m_NodeGrid[nodeId])) {
				anyChange = true;
			}
		}
	}

	if (anyChange) {
		// UpdateNodeCosts only calculates Materials for Right and Down directions, so each PathNode's Up and Left direction Materials need to be matched to the respective neighbor's opposite direction Materials.
		// For example, this PathNode's Left Material is its Left neighbor's Right Material.
		auto mapNeighborMaterials = [this](int nodeId) {
			PathNode* node = &m_NodeGrid[nodeId];
			if (node->Right) {
				node->Right->LeftMaterial = node->RightMaterial;
			}
			if (node->Down) {
				node->Down->UpMaterial = node->DownMaterial;
			}
			if (node->UpRight) {
				node->UpRight->DownLeftMaterial = node->UpRightMaterial;
			}
			if (node->RightDown) {
				node->RightDown->LeftUpMaterial = node->RightDownMaterial;
			}
		};
		if (nodeVec.size() >= c_ParallelThreshold) {
			std::for_each(std::execution::par_unseq, nodeVec.begin(), nodeVec.end(), mapNeighborMaterials);
		} else {
			for (int nodeId: nodeVec) {
				mapNeighborMaterials(nodeId);
			}
		}

		m_CostRevision.fetch_add(1, std::memory_order_release);
		std::lock_guard<std::mutex> lock(m_PathCacheMutex);
		m_PathCache.clear();
	}

	return anyChange;
}

bool PathFinder::UpdateNodeListWhenIdle(const std::vector<int>& nodeVec) {
	if (nodeVec.empty()) {
		return false;
	}
	// Only queue here; callers re-check idleness under the terrain material lock and then apply it via
	// FlushPendingNodeUpdates. SolvePath reads node adjacency and material pointers directly, so never mutate them here.
	m_PendingNodeUpdates.insert(m_PendingNodeUpdates.end(), nodeVec.begin(), nodeVec.end());
	if (m_PendingNodeUpdates.size() > m_NodeGrid.size()) {
		std::sort(m_PendingNodeUpdates.begin(), m_PendingNodeUpdates.end());
		m_PendingNodeUpdates.erase(std::unique(m_PendingNodeUpdates.begin(), m_PendingNodeUpdates.end()), m_PendingNodeUpdates.end());
	}
	return false;
}

bool PathFinder::FlushPendingNodeUpdates() {
	if (m_PendingNodeUpdates.empty() || m_CurrentPathingRequests.load() != 0) {
		return false;
	}

	std::vector<int> nodeVec;
	nodeVec.swap(m_PendingNodeUpdates);
	std::sort(nodeVec.begin(), nodeVec.end());
	nodeVec.erase(std::unique(nodeVec.begin(), nodeVec.end()), nodeVec.end());
	return UpdateNodeList(nodeVec);
}

void PathFinder::MarkBoxNavigable(Box box, bool navigable) {
	std::vector<int> pathNodesInBox = GetNodeIdsInBox(box);
	if (pathNodesInBox.size() >= 512) {
		std::for_each(
		    std::execution::par_unseq,
		    pathNodesInBox.begin(),
		    pathNodesInBox.end(),
		    [this, navigable](int nodeId) {
			    PathNode* node = &m_NodeGrid[nodeId];
			    node->m_Navigable = navigable;
		    });
	} else {
		for (int nodeId: pathNodesInBox) {
			m_NodeGrid[nodeId].m_Navigable = navigable;
		}
	}
	m_CostRevision.fetch_add(1, std::memory_order_release);
	std::lock_guard<std::mutex> lock(m_PathCacheMutex);
	m_PathCache.clear();
}

void PathFinder::MarkAllNodesNavigable(bool navigable) {
	for (PathNode& node: m_NodeGrid) {
		node.m_Navigable = navigable;
	}
	m_CostRevision.fetch_add(1, std::memory_order_release);
	std::lock_guard<std::mutex> lock(m_PathCacheMutex);
	m_PathCache.clear();
}

RTE::PathNode* PathFinder::GetPathNodeAtGridCoords(int x, int y) {
	int nodeId = ConvertCoordsToNodeId(x, y);
	return nodeId != -1 ? &m_NodeGrid[nodeId] : nullptr;
}

int PathFinder::ConvertCoordsToNodeId(int x, int y) const {
	if (m_WrapsX) {
		x = x % m_GridWidth;
		x = x < 0 ? x + m_GridWidth : x;
	}

	if (m_WrapsY) {
		y = y % m_GridHeight;
		y = y < 0 ? y + m_GridHeight : y;
	}

	if (x < 0 || x >= m_GridWidth || y < 0 || y >= m_GridHeight) {
		return -1;
	}

	return (y * m_GridWidth) + x;
}

PathFinder::DebugStats PathFinder::GetDebugStats() {
	DebugStats stats;
	stats.TotalRequests = s_DbgTotalRequests.load(std::memory_order_relaxed);
	stats.CacheHits = s_DbgCacheHits.load(std::memory_order_relaxed);
	stats.Solved = s_DbgSolved.load(std::memory_order_relaxed);
	stats.NoSolution = s_DbgNoSolution.load(std::memory_order_relaxed);
	stats.StartEndSame = s_DbgStartEndSame.load(std::memory_order_relaxed);
	stats.ActiveRequests = s_DbgActiveRequests.load(std::memory_order_relaxed);
	const uint64_t timedSolves = s_DbgTimedSolves.load(std::memory_order_relaxed);
	if (timedSolves > 0) {
		stats.AverageSolveMs = static_cast<double>(s_DbgTotalSolveNs.load(std::memory_order_relaxed)) / static_cast<double>(timedSolves) / 1000000.0;
	}
	stats.MaxSolveMs = static_cast<double>(s_DbgMaxSolveNs.load(std::memory_order_relaxed)) / 1000000.0;
	stats.LastSolveMs = static_cast<double>(s_DbgLastSolveNs.load(std::memory_order_relaxed)) / 1000000.0;
	return stats;
}

void PathFinder::DebugRender(BITMAP* targetBitmap, const Vector& targetPos, int screenId) const {
	if (!targetBitmap || m_NodeGrid.empty()) {
		return;
	}
	const float zoom = g_CameraMan.GetZoom(screenId);
	if (zoom <= 0.0F) {
		return;
	}
	const float cellPixels = static_cast<float>(m_NodeDimension) * zoom;
	const float worldLeft = targetPos.m_X;
	const float worldTop = targetPos.m_Y;
	const float worldRight = worldLeft + static_cast<float>(targetBitmap->w) / zoom;
	const float worldBottom = worldTop + static_cast<float>(targetBitmap->h) / zoom;

	int firstCellX = static_cast<int>(std::floor(worldLeft / static_cast<float>(m_NodeDimension)));
	int lastCellX = static_cast<int>(std::floor(worldRight / static_cast<float>(m_NodeDimension)));
	int firstCellY = static_cast<int>(std::floor(worldTop / static_cast<float>(m_NodeDimension)));
	int lastCellY = static_cast<int>(std::floor(worldBottom / static_cast<float>(m_NodeDimension)));
	if (!m_WrapsX) {
		firstCellX = std::max(firstCellX, 0);
		lastCellX = std::min(lastCellX, m_GridWidth - 1);
	}
	if (!m_WrapsY) {
		firstCellY = std::max(firstCellY, 0);
		lastCellY = std::min(lastCellY, m_GridHeight - 1);
	}

	auto wrapCoord = [](int value, int count) {
		if (count <= 0) {
			return 0;
		}
		value %= count;
		return value < 0 ? value + count : value;
	};
	auto materialPassable = [](const Material* material) {
		if (!material) {
			return false;
		}
		const int index = material->GetIndex();
		return index == MaterialColorKeys::g_MaterialAir || (index != MaterialColorKeys::g_MaterialDoor && material->GetIntegrity() <= c_PathFindingDefaultDigStrength);
	};

	const int cellSize = std::max(1, static_cast<int>(std::round(cellPixels)));
	for (int cellY = firstCellY; cellY <= lastCellY; ++cellY) {
		const int gridY = m_WrapsY ? wrapCoord(cellY, m_GridHeight) : cellY;
		for (int cellX = firstCellX; cellX <= lastCellX; ++cellX) {
			const int gridX = m_WrapsX ? wrapCoord(cellX, m_GridWidth) : cellX;
			const int nodeId = ConvertCoordsToNodeId(gridX, gridY);
			if (nodeId < 0) {
				continue;
			}
			const PathNode& node = m_NodeGrid[nodeId];

			int color = g_GreenColor;
			if (!node.m_Navigable) {
				color = g_RedColor;
			} else {
				bool anyDiggable = false;
				bool anyBlocked = false;
				for (const Material* material: node.AdjacentNodeBlockingMaterials) {
					if (!material) {
						continue;
					}
					const int materialIndex = material->GetIndex();
					if (materialIndex == MaterialColorKeys::g_MaterialDoor) {
						anyBlocked = true;
					} else if (materialIndex != MaterialColorKeys::g_MaterialAir) {
						if (material->GetIntegrity() > c_PathFindingDefaultDigStrength) {
							anyBlocked = true;
						} else if (material->GetIntegrity() > 0.0F) {
							anyDiggable = true;
						}
					}
				}
				const int centerMaterialPixel = g_SceneMan.GetTerrain()->GetMaterialPixel(node.Pos.GetFloorIntX(), node.Pos.GetFloorIntY());
				const Material* centerMaterial = g_SceneMan.GetMaterialFromID(centerMaterialPixel);
				const bool centerBlocked = centerMaterial && !materialPassable(centerMaterial);
				if (centerBlocked || anyBlocked) {
					color = g_RedColor;
				} else if (anyDiggable) {
					color = g_YellowGlowColor;
				}
			}

			const int left = static_cast<int>(std::floor((static_cast<float>(cellX * static_cast<int>(m_NodeDimension)) - targetPos.m_X) * zoom));
			const int top = static_cast<int>(std::floor((static_cast<float>(cellY * static_cast<int>(m_NodeDimension)) - targetPos.m_Y) * zoom));
			const int right = left + cellSize - 1;
			const int bottom = top + cellSize - 1;
			if (right < 0 || bottom < 0 || left >= targetBitmap->w || top >= targetBitmap->h) {
				continue;
			}
			if (cellSize >= 4) {
				rect(targetBitmap, left, top, right, bottom, color);
			} else {
				putpixel(targetBitmap, left, top, color);
			}
			const int centerX = left + cellSize / 2;
			const int centerY = top + cellSize / 2;
			putpixel(targetBitmap, centerX, centerY, color);
		}
	}
}
