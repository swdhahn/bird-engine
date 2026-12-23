#ifndef BIRD_WORLD_WORLDSTREAMER_H
#define BIRD_WORLD_WORLDSTREAMER_H

#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../jobs/JobSystem.h"
#include "../scene/components/Component.h"
#include "../util/Constants.h"
#include "CellLoader.h"
#include "WorldGrid.h"

namespace bird {

class Scene;

/** Progress of one streamed cell. */
enum class CellState : uint8_t {
	Unloaded,
	Queued,		 // wanted, waiting for a worker
	Loading,	 // being read on a worker
	Activating,	 // entering the scene, a part per frame
	Active,
	Failed	// logged; retried after the viewer leaves and returns
};

/** Placement and reach of one kind of streamed content. */
struct BIRD_NO_EXPORT StreamingLayerSettings {
	std::string name;
	WorldGrid grid;
	/** Cells nearer than this to a source load. */
	float loadRadius = 512.0f;
	/** Cells farther than this from every source unload; 0 uses 1.25 x loadRadius. */
	float unloadRadius = 0.0f;
};

/** Cells per state, over all layers. */
struct StreamingStats {
	uint32_t queued = 0;
	uint32_t loading = 0;
	uint32_t activating = 0;
	uint32_t active = 0;
	uint32_t failed = 0;
};

/**
 * Loads and unloads parts of an unbounded world around StreamingSources.
 *
 * Content is organized in layers (near terrain, distant terrain, foliage,
 * objects), each with its own grid, radius and CellLoader. Files are read on
 * worker threads, nearest cells first; finished cells then enter the scene on
 * the main thread a part at a time, within a per-frame budget. Every active
 * cell is a child Scene of the owner, removed as a whole when it unloads.
 *
 * Streaming continues while the simulation is paused, so the editor can fly
 * through a streamed world.
 *
 * Complexity per update: O(cells within the load radius).
 */
class WorldStreamer : public Component {
   public:
	/** Starts JobSystem::defaultWorkerCount() threads. */
	WorldStreamer();
	BIRD_NO_EXPORT explicit WorldStreamer(uint32_t workerThreads);
	~WorldStreamer() override;

	/** @throws std::logic_error when the owner is not a Scene. */
	void init() override;
	/** Unloads every cell. */
	void deinit() override;

	/**
	 * Adds a kind of content.
	 * @return The layer's index, used by the per-cell calls below.
	 * @throws std::invalid_argument for a null loader, or a cell size or
	 *         radius that is not positive and finite, or an unload radius
	 *         below the load radius.
	 */
	BIRD_NO_EXPORT uint32_t addLayer(
			const StreamingLayerSettings& settings, std::unique_ptr<CellLoader> loader);

	/** Main-thread time per frame for activating and unloading (default 2 ms). */
	void setBudgetMilliseconds(float milliseconds);
	float getBudgetMilliseconds() const {
		return m_budgetMs;
	}

	/**
	 * Advances streaming around the given positions. The application calls
	 * this every frame with the positions of the StreamingSources.
	 */
	BIRD_NO_EXPORT void update(const std::vector<WorldVector3>& sources);

	/**
	 * Blocks until every wanted cell is active or failed: for loading screens
	 * and teleports. Does nothing without sources.
	 */
	BIRD_NO_EXPORT void finishLoading(const std::vector<WorldVector3>& sources);
	/** finishLoading() around the current sources. */
	void finishLoading();

	uint32_t getLayerCount() const {
		return static_cast<uint32_t>(m_layers.size());
	}
	/** @throws std::out_of_range for an unknown layer. */
	CellState getCellState(uint32_t layer, int32_t cellX, int32_t cellZ) const;
	/** Scene of an activating or active cell, else null. @throws std::out_of_range. */
	Scene* getCellScene(uint32_t layer, int32_t cellX, int32_t cellZ) const;
	/**
	 * Keeps a cell loaded wherever the sources are (the editor pins cells with
	 * unsaved edits). @throws std::out_of_range for an unknown layer.
	 */
	void setCellPinned(uint32_t layer, int32_t cellX, int32_t cellZ, bool pinned);

	StreamingStats getStats() const;
	/** Cells with a scene unloaded so far; pointers into cells are stale once it changes. */
	uint64_t getUnloadCount() const {
		return m_unloadCount;
	}

	/** Advances every initialized streamer. Called by Application::tick(). */
	BIRD_NO_EXPORT static void _updateAll();

   private:
	struct Cell {
		CellState state = CellState::Queued;
		/** From the nearest source. */
		double distance = 0.0;
		CancellationToken token;
		std::future<std::unique_ptr<CellContent>> pending;
		std::unique_ptr<CellContent> content;
		Scene* scene = nullptr;
	};
	struct Layer {
		StreamingLayerSettings settings;
		std::unique_ptr<CellLoader> loader;
		std::unordered_map<CellCoord, Cell, CellCoordHash> cells;
		std::unordered_set<CellCoord, CellCoordHash> pinned;
		/** Sources of the last search for cells to load. */
		std::vector<WorldVector3> searched;
	};

	const Layer& layerAt(uint32_t layer) const;
	void requestCells(Layer& layer, const std::vector<WorldVector3>& sources);
	void startJobs();
	void collectResults();
	void activateCells(double deadline);
	void unloadCells(double deadline);
	void unload(Cell& cell);
	void fail(const Layer& layer, const CellCoord& coord, Cell& cell, const char* reason);
	Scene* owner();

	std::vector<std::unique_ptr<Layer>> m_layers;
	float m_budgetMs = 2.0f;
	bool m_unloadedSinceSweep = false;
	uint64_t m_unloadCount = 0;
	/** Last, so it joins its threads before the loaders they use are destroyed. */
	JobSystem m_jobs;
};

}  // namespace bird

#endif	// BIRD_WORLD_WORLDSTREAMER_H
