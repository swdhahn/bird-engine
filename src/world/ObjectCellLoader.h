#ifndef BIRD_WORLD_OBJECTCELLLOADER_H
#define BIRD_WORLD_OBJECTCELLLOADER_H

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "../serialization/Json.h"
#include "../serialization/UUID.h"
#include "CellLoader.h"

namespace bird {

class WorldObject;

/** Which streamed objects exist now, shared by the cells of one layer. Main thread. */
class ObjectResidents {
   public:
	/** @param reach Distance from the viewer within which moving objects survive. */
	ObjectResidents(WorldGrid grid, float reach) : grid(grid), reach(reach) {}

	/** Whether an object loaded earlier is still alive, in whatever cell. */
	bool isAlive(const UUID& id) const;
	void remember(const WorldObject& object);

	/**
	 * Hands a cell's moving objects to the cells they are in now. One that is
	 * near the viewer but in no loaded cell joins the owner scene for good;
	 * the rest unload with the cell and start over from the file next time.
	 * Rigid bodies keep their velocity.
	 */
	void releaseCell(const CellCoord& coord, Scene& cell);

	WorldGrid grid;
	float reach;
	WorldVector3 viewer{0.0};
	/** Null while the world closes: then nothing moves. */
	Scene* owner = nullptr;
	std::unordered_map<CellCoord, Scene*, CellCoordHash> scenes;

   private:
	std::unordered_map<UUID, uint64_t> m_entities;
};

/** Streams the objects of scene files, one file per cell, one object per step. */
class ObjectCellLoader : public CellLoader {
   public:
	using Cells = std::unordered_set<CellCoord, CellCoordHash>;

	/** @param suffix File name after the cell's coordinates. */
	ObjectCellLoader(std::string directory, const char* suffix, Cells cells,
			std::shared_ptr<ObjectResidents> residents);

	bool hasCell(const CellCoord& coord) const override {
		return m_cells.count(coord) != 0;
	}
	std::unique_ptr<CellContent> load(
			const CellCoord& coord, const CancellationToken& token) const override;
	void beginUpdate(const WorldVector3& viewer) override {
		m_residents->viewer = viewer;
	}

	/** Replaces the set of cells that have a file, after a save. */
	void setCells(Cells cells) {
		m_cells = std::move(cells);
	}

	/**
	 * Reads a cell file. Any thread.
	 * @return The stored objects, a JSON array.
	 * @throws std::runtime_error when the file is missing or malformed.
	 */
	static JsonValue readObjects(const std::string& path);
	/** The file text for a cell's objects (a JSON array). */
	static std::string writeObjects(JsonValue objects);

   private:
	std::string m_directory;
	const char* m_suffix;
	Cells m_cells;
	std::shared_ptr<ObjectResidents> m_residents;
};

}  // namespace bird

#endif	// BIRD_WORLD_OBJECTCELLLOADER_H
