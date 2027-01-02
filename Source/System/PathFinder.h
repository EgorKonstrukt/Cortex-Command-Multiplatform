#pragma once

#include "Box.h"
#include "System/MicroPather/micropather.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <list>
#include <memory>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace RTE {

	class Scene;
	class Material;

	/// Information required to make an async pathing request.
	struct PathRequest {
		bool complete = false;
		int status = micropather::MicroPather::NO_SOLUTION;
		std::list<Vector> path;
		float pathLength = 0.0f;
		float totalCost = 0.0f;
		Vector startPos;
		Vector targetPos;
	};

	using PathCompleteCallback = std::function<void(std::shared_ptr<volatile PathRequest>)>;

	/// Contains everything related to a PathNode on the path grid used by PathFinder.
	struct PathNode {

		static constexpr int c_MaxAdjacentNodeCount = 8; //!< The maximum number of adjacent PathNodes to any given PathNode. Thusly, also the number of directions for PathNodes to be in.

		Vector Pos; //!< Absolute position of the center of this PathNode in the scene.

		bool m_Navigable; //!< Whether this node can be navigated through.

		/// Pointers to all adjacent PathNodes, in clockwise order with top first. These are not owned, and may be 0 if adjacent to non-wrapping scene border.
		std::array<PathNode*, c_MaxAdjacentNodeCount> AdjacentNodes;
		PathNode*& Up = AdjacentNodes[0];
		PathNode*& UpRight = AdjacentNodes[1];
		PathNode*& Right = AdjacentNodes[2];
		PathNode*& RightDown = AdjacentNodes[3];
		PathNode*& Down = AdjacentNodes[4];
		PathNode*& DownLeft = AdjacentNodes[5];
		PathNode*& Left = AdjacentNodes[6];
		PathNode*& LeftUp = AdjacentNodes[7];

		/// The strongest material between us and our adjacent PathNodes, in clockwise order with top first.
		std::array<const Material*, c_MaxAdjacentNodeCount> AdjacentNodeBlockingMaterials;
		const Material*& UpMaterial = AdjacentNodeBlockingMaterials[0];
		const Material*& UpRightMaterial = AdjacentNodeBlockingMaterials[1];
		const Material*& RightMaterial = AdjacentNodeBlockingMaterials[2];
		const Material*& RightDownMaterial = AdjacentNodeBlockingMaterials[3];
		const Material*& DownMaterial = AdjacentNodeBlockingMaterials[4];
		const Material*& DownLeftMaterial = AdjacentNodeBlockingMaterials[5];
		const Material*& LeftMaterial = AdjacentNodeBlockingMaterials[6];
		const Material*& LeftUpMaterial = AdjacentNodeBlockingMaterials[7];

		/// Constructor method used to instantiate a PathNode object in system memory and make it ready for use.
		/// @param pos Absolute position of the center of the PathNode in the scene.
		explicit PathNode(const Vector& pos);
	};

	/// A class encapsulating and implementing pathfinding on a grid overlaying the scene.
	class PathFinder {

	public:
#pragma region Creation
		/// Constructor method used to instantiate a PathFinder object.
		/// @param nodeDimension The width and height in scene pixels that of each PathNode should represent.
		/// @param allocate The block size that the PathNode cache is allocated from. Should be about a fourth of the total number of PathNodes.
		PathFinder(int nodeDimension);

		/// Makes the PathFinder object ready for use.
		/// @param nodeDimension The width and height in scene pixels that of each PathNode should represent.
		/// @return An error return value signaling success or any particular failure. Anything below 0 is an error signal.
		int Create(int nodeDimension);
#pragma endregion

#pragma region Destruction
		/// Destructor method used to clean up a PathFinder object before deletion.
		~PathFinder();

		/// Destroys and resets (through Clear()) this PathFinder object.
		void Destroy();

		/// Resets the entire PathFinder object to the default settings or values.
		void Reset() { Clear(); }
#pragma endregion

#pragma region PathFinding
		/// Calculates and returns the least difficult path between two points on the current scene.
		/// This is synchronous, and will block the current thread!
		/// @param start Start positions on the scene to find the path between.
		/// @param end End positions on the scene to find the path between.
		/// @param pathResult A list which will be filled out with waypoints between the start and end.
		/// @param totalCostResult The total minimum difficulty cost calculated between the two points on the scene.
		/// @param jumpHeight How high, in metres, the search can jump vertically.
		/// @param digStrength What material strength the search is capable of digging through.
		/// @return Success or failure, expressed as SOLVED, NO_SOLUTION, or START_END_SAME.
		int CalculatePath(Vector start, Vector end, std::list<Vector>& pathResult, float& totalCostResult, float jumpHeight, float digStrength);

		/// Calculates and returns the least difficult path between two points on the current scene.
		/// This is asynchronous and thus will not block the current thread.
		/// @param start Start positions on the scene to find the path between.
		/// @param end End positions on the scene to find the path between.
		/// @param jumpHeight How high, in metres, the search can jump vertically.
		/// @param digStrength What material strength the search is capable of digging through.
		/// @param callback The callback function to be run when the path calculation is completed.
		/// @return A shared pointer to the volatile PathRequest to be used to track whether the asynchronous path calculation has been completed, and check its results.
		std::shared_ptr<volatile PathRequest> CalculatePathAsync(Vector start, Vector end, float jumpHeight, float digStrength, PathCompleteCallback callback = nullptr);

		// <summary>
		/// Returns how many pathfinding requests are currently active.
		/// @return How many pathfinding requests are currently active.
		int GetCurrentPathingRequests() const { return m_CurrentPathingRequests.load(); }

		/// Recalculates all the costs between all the PathNodes by tracing lines in the material layer and summing all the material strengths for each encountered pixel. Also resets the pather itself.
		void RecalculateAllCosts();

		/// Recalculates the costs between all the PathNodes touching a deque of specific rectangular areas (which will be wrapped). Also resets the pather itself, if necessary.
		/// @param boxList The deque of Boxes representing the updated areas.
		/// @param nodeUpdateLimit The maximum number of PathNodes we'll try to update this frame. True PathNode update count can be higher if we received a big box, as we always do at least 1 box.
		/// @return The set of PathNode ids that were updated.
		std::vector<int> RecalculateAreaCosts(std::deque<Box>& boxList, size_t nodeUpdateLimit);

		/// Updates a set of PathNodes, adjusting their transitions.
		/// This does NOT update the pather, which is required if PathNode costs changed.
		/// @param nodeVec The set of PathNode IDs to update.
		/// @return Whether any PathNode costs changed.
		bool UpdateNodeList(const std::vector<int>& nodeVec);

		/// Queues a set of PathNodes to be applied later, when this PathFinder is idle. Never applies the update itself.
		/// Callers must apply deferred updates via FlushPendingNodeUpdates while holding the terrain material lock and after confirming no async requests are active.
		/// @note Must only be called from the main thread.
		/// @param nodeVec The set of PathNode IDs to queue.
		/// @return Always false, since the update is deferred.
		bool UpdateNodeListWhenIdle(const std::vector<int>& nodeVec);

		/// Applies any queued node updates if this PathFinder has no active async pathing requests.
		/// @note Must only be called from the main thread, with the terrain material lock held and no active async requests.
		/// @return Whether any PathNode costs changed.
		bool FlushPendingNodeUpdates();

		/// Whether this PathFinder has node cost updates waiting for its active async pathing requests to finish.
		/// @note Must only be called from the main thread.
		/// @return Whether deferred node updates are pending.
		bool HasPendingNodeUpdates() const { return !m_PendingNodeUpdates.empty(); }

		/// Gets the mutex serializing temporary terrain door-material overrides with path requests reading terrain material pixels.
		/// Lock order is terrain material mutex, then m_PathCacheMutex. Async workers take this mutex only inside FindClosestNodeToPosition and release it before taking m_PathCacheMutex.
		/// Never wait for active pathing requests while holding this mutex.
		/// @return The shared terrain material access mutex.
		static std::mutex& GetTerrainMaterialAccessMutex();

		/// Returns whether two position represent the same path nodes.
		/// @param pos1 First coordinates to compare.
		/// @param pos2 Second coordinates to compare.
		/// @return Whether both coordinates represent the same path node.
		bool PositionsAreTheSamePathNode(const Vector& pos1, const Vector& pos2) const;

		/// Marks a box as being navigable or not.
		/// @param box The Box of which all PathNodes that should have their navigable status changed.
		/// @param navigable Whether or not the nodes in this box should be navigable.
		void MarkBoxNavigable(Box box, bool navigable);

		/// Marks a box as being navigable or not.
		/// @param box The Box of which all PathNodes that should have their navigable status changed.
		/// @param navigable Whether or not the nodes in this box should be navigable.
		void MarkAllNodesNavigable(bool navigable);
#pragma endregion

#pragma region Misc
		/// Aggregate pathfinding statistics for the debug overlays.
		struct DebugStats {
			uint64_t TotalRequests = 0;
			uint64_t CacheHits = 0;
			uint64_t Solved = 0;
			uint64_t NoSolution = 0;
			uint64_t StartEndSame = 0;
			int ActiveRequests = 0;
			double AverageSolveMs = 0.0;
			double MaxSolveMs = 0.0;
			double LastSolveMs = 0.0;
		};

		/// Gets aggregate pathfinding statistics since startup.
		/// @return A snapshot of the debug statistics.
		static DebugStats GetDebugStats();

		/// Draws a debug rendering for this pathfinder to a BITMAP of choice.
		/// @param targetBitmap A pointer to a BITMAP to draw on.
		/// @param targetPos The offset into the scene where the target bitmap's upper left corner is located.
		/// @param screenId The screen whose camera zoom should be applied to the debug lines.
		void DebugRender(BITMAP* targetBitmap, const Vector& targetPos = Vector(), int screenId = 0) const;

		/// Gets the pathfinder grid width in nodes.
		int GetGridWidth() const { return m_GridWidth; }

		/// Gets the pathfinder grid height in nodes.
		int GetGridHeight() const { return m_GridHeight; }

		/// Gets the pathfinder node dimension in pixels.
		int GetNodeDimension() const { return m_NodeDimension; }

		/// Gets the number of entries currently cached by this pathfinder.
		size_t GetCacheEntryCount() const {
			std::lock_guard<std::mutex> lock(m_PathCacheMutex);
			return m_PathCache.size();
		}
#pragma endregion

	private:
		static constexpr float c_NodeCostChangeEpsilon = 5.0F; //!< The minimum change in a PathNodes's cost for the pathfinder to recognize a change and reset itself. This is so minor changes (e.g. blood particles) don't force constant pathfinder resets.

		/// Key identifying a cached path result.
		struct PathCacheKey {
			int StartNode = -1;
			int EndNode = -1;
			int JumpVertical = 0;
			int JumpDiagonal = 0;
			uint32_t DigStrengthBits = 0;
			bool Flying = false;

			bool operator==(const PathCacheKey& other) const {
				return StartNode == other.StartNode && EndNode == other.EndNode && JumpVertical == other.JumpVertical && JumpDiagonal == other.JumpDiagonal && DigStrengthBits == other.DigStrengthBits && Flying == other.Flying;
			}
		};

		struct PathCacheKeyHash {
			size_t operator()(const PathCacheKey& key) const noexcept {
				uint64_t hash = 1469598103934665603ULL;
				auto mix = [&hash](uint32_t value) {
					hash ^= value;
					hash *= 1099511628211ULL;
				};
				mix(static_cast<uint32_t>(key.StartNode));
				mix(static_cast<uint32_t>(key.EndNode));
				mix(static_cast<uint32_t>(key.JumpVertical));
				mix(static_cast<uint32_t>(key.JumpDiagonal));
				mix(key.DigStrengthBits);
				mix(key.Flying ? 1U : 0U);
				return static_cast<size_t>(hash);
			}
		};

		struct PathCacheEntry {
			uint64_t Revision = 0;
			int Status = micropather::MicroPather::NO_SOLUTION;
			float TotalCost = 0.0F;
			std::vector<int> NodePath;
		};

		std::vector<PathNode> m_NodeGrid; //!< The array of PathNodes representing the grid on the scene.
		unsigned int m_NodeDimension; //!< The width and height of each PathNode, in pixels on the scene.
		Vector m_Offset;
		int m_GridWidth; //!< The width of the pathing grid, in PathNodes.
		int m_GridHeight; //!< The height of the pathing grid, in PathNodes.
		bool m_WrapsX; //!< Whether the pathing grid wraps on the X axis.
		bool m_WrapsY; //!< Whether the pathing grid wraps on the Y axis.
		std::atomic<int> m_CurrentPathingRequests; //!< The number of active async pathing requests.
		mutable std::atomic<uint64_t> m_CostRevision; //!< Incremented whenever any node cost changes, invalidating cached paths.
		mutable std::mutex m_PathCacheMutex; //!< Guards the path result cache.
		mutable std::unordered_map<PathCacheKey, PathCacheEntry, PathCacheKeyHash> m_PathCache; //!< Caches recently solved paths so repeated requests (e.g. AI item scans) are nearly free.
		std::vector<int> m_PendingNodeUpdates; //!< PathNode IDs whose costs changed while async pathing requests were active; applied once the PathFinder is idle.

#pragma region Path Cost Updates
		/// Solves the path between two node IDs with a flat-array A* search.
		/// @param startNodeId The ID of the start node.
		/// @param endNodeId The ID of the end node.
		/// @param totalCostResult Filled with the total cost of the best path.
		/// @param nodePath Filled with the node IDs along the path, from start to end inclusive.
		/// @return SOLVED, NO_SOLUTION, or START_END_SAME.
		int SolvePath(int startNodeId, int endNodeId, float& totalCostResult, std::vector<int>& nodePath) const;
		/// Helper function for getting the strongest material we need to path though between PathNodes.
		/// @param start Origin point.
		/// @param end Destination point.
		/// @return The strongest material.
		const Material* StrongestMaterialAlongLine(const Vector& start, const Vector& end) const;

		/// Helper function for updating all the values of cost edges going out from a specific PathNodes.
		/// This does NOT update the pather, which is required before solving more paths after calling this.
		/// @param node The PathNode to update all costs of. It's safe to pass nullptr here. OWNERSHIP IS NOT TRANSFERRED!
		/// @return Whether the PathNodes costs changed.
		bool UpdateNodeCosts(PathNode* node) const;

		/// Helper function for getting the PathNode ids in a Box.
		/// @param box The Box of which all PathNodes it touches should be returned.
		/// @return A list of the PathNode ids inside the box.
		std::vector<int> GetNodeIdsInBox(Box box);

		/// Helper function to determine if a node is on solid fround.
		/// @param node The node we're checking.
		/// @return Whether the node is on solid ground.
		bool NodeIsOnSolidGround(const PathNode& node) const;

		/// Returns whether this Material is passable when snapping a position to a PathNode center.
		/// Door material is always allowed for snapping because own-team doors are only erased while building a team's graph; graph edges still block remaining door material in SolvePath.
		/// @param material The Material to check.
		/// @return Whether the Material is passable for node snapping.
		bool IsMaterialPassable(const Material& material) const;

		/// Finds the path node nearest to the given scene position whose center is not inside impassable material, falling back to the nearest node if none is.
		/// @param pos The scene position to find a node for.
		/// @return The best path node for this position, or nullptr if there are none.
		PathNode* FindClosestNodeToPosition(const Vector& pos) const;

		/// Gets the average cost for all transitions out of this PathNode, ignoring infinities/unpathable transitions.
		/// @param node The PathNode to get the average transition cost for.
		/// @return The average transition cost.
		float GetNodeAverageTransitionCost(const PathNode& node) const;
#pragma endregion

		/// Gets the PathNode at the given coordinates.
		/// @param x The X coordinate, in PathNodes.
		/// @param y The Y coordinate, in PathNodes.
		/// @return The PathNode at the given coordinates.
		PathNode* GetPathNodeAtGridCoords(int x, int y);

		/// Gets the PathNode id at the given coordinates.
		/// @param x The X coordinate, in PathNodes.
		/// @param y The Y coordinate, in PathNodes.
		/// @return The PathNode id at the given coordinates.
		int ConvertCoordsToNodeId(int x, int y) const;

		/// Clears all the member variables of this PathFinder, effectively resetting the members of this abstraction level only.
		void Clear();

		// Disallow the use of some implicit methods.
		PathFinder(const PathFinder& reference) = delete;
		PathFinder& operator=(const PathFinder& rhs) = delete;
	};
} // namespace RTE
