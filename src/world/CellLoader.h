#ifndef BIRD_WORLD_CELLLOADER_H
#define BIRD_WORLD_CELLLOADER_H

#include <memory>

#include "../jobs/JobSystem.h"
#include "WorldGrid.h"

namespace bird {

class Scene;

/** What a loader read for one cell. Created on a worker, used on the main thread. */
class CellContent {
   public:
	/** May run on a worker when the cell was cancelled before activation. */
	virtual ~CellContent() = default;

	/**
	 * Adds the next small part of the content to the cell's live scene.
	 * Called repeatedly, under a time budget.
	 * @return True once the cell is complete.
	 */
	virtual bool activate(Scene& cell) = 0;

	/** Called before the cell's scene is destroyed, even if activation was partial. */
	virtual void deactivate(Scene& /*cell*/) {}
};

/** Supplies one kind of content (terrain, foliage, objects) cell by cell. */
class CellLoader {
   public:
	virtual ~CellLoader() = default;

	/** Whether a cell has anything to load. Main thread; called often. */
	virtual bool hasCell(const CellCoord& coord) const = 0;

	/**
	 * Reads and prepares a cell. Runs on worker threads, several at a time.
	 * @param token Cancelled when the cell is no longer wanted; the loader may
	 *        then return null.
	 * @throws any exception to mark the cell as failed.
	 */
	virtual std::unique_ptr<CellContent> load(
			const CellCoord& coord, const CancellationToken& token) const = 0;

	/** Main-thread hook, once per streamer update before cells load or unload. */
	virtual void beginUpdate(const WorldVector3& /*viewer*/) {}

	/** Main-thread hook, once per streamer update after cells changed. */
	virtual void update(const WorldVector3& /*viewer*/) {}
};

}  // namespace bird

#endif	// BIRD_WORLD_CELLLOADER_H
