#ifndef BIRD_WORLD_FOLIAGECELLLOADER_H
#define BIRD_WORLD_FOLIAGECELLLOADER_H

#include <memory>
#include <string>
#include <vector>

#include "CellLoader.h"
#include "FoliageOverrides.h"
#include "WorldManifest.h"

namespace bird {

class FoliagePrototype;
class FoliageSystem;
class HeightField;
class TerrainTileSource;

/**
 * Grows foliage on terrain tiles and applies the painted changes. What grows
 * in a cell depends only on its tile and the rules, never on the order cells
 * load in, so a cell looks the same on every visit.
 */
class FoliageCellLoader : public CellLoader {
   public:
	/**
	 * @param directory World directory holding the painted changes; empty for none.
	 * @param source Ground the plants stand on.
	 * @param palette Prototypes by palette index, shared by every cell.
	 * @param rules Rules this loader grows (they share one load radius).
	 */
	FoliageCellLoader(std::string directory, std::shared_ptr<const TerrainTileSource> source,
			std::vector<std::shared_ptr<FoliagePrototype>> palette,
			std::vector<WorldFoliageRule> rules, bool trample);

	bool hasCell(const CellCoord& coord) const override;
	std::unique_ptr<CellContent> load(
			const CellCoord& coord, const CancellationToken& token) const override;

	/** Whether this loader grows a palette prototype. */
	bool grows(uint32_t prototype) const;

	/**
	 * What the rules alone grow, per palette index. Any thread.
	 * @throws std::runtime_error when the tile cannot be read or generated, or a
	 *         rule is so dense that ids would collide.
	 */
	std::vector<std::vector<FoliageInstance>> grow(const CellCoord& coord) const;

	/**
	 * The changes that turn the grown foliage of a cell into its current
	 * state. Prototypes other loaders grow are left empty.
	 */
	FoliageOverrides difference(const CellCoord& coord, const FoliageSystem& current) const;

   private:
	/** Removes the plants the world's generator does not want. */
	void thin(std::vector<FoliageInstance>& plants, const HeightField& ground, uint32_t prototype,
			const CellCoord& coord, uint32_t seed) const;

	std::string m_directory;
	std::shared_ptr<const TerrainTileSource> m_source;
	std::vector<std::shared_ptr<FoliagePrototype>> m_palette;
	std::vector<WorldFoliageRule> m_rules;
	bool m_trample;
};

}  // namespace bird

#endif	// BIRD_WORLD_FOLIAGECELLLOADER_H
