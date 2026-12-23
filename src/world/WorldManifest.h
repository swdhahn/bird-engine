#ifndef BIRD_WORLD_WORLDMANIFEST_H
#define BIRD_WORLD_WORLDMANIFEST_H

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "../foliage/FoliageScatter.h"
#include "../serialization/Json.h"
#include "../terrain/TerrainFormat.h"
#include "WorldGrid.h"

namespace bird {

/** One kind of streamed content in a world directory. */
struct WorldLayerManifest {
	float loadRadius = 512.0f;
	/** Edge of this layer's cells, in world cells. */
	uint32_t cellScale = 1;
	/** Cells that have a file. */
	std::unordered_set<CellCoord, CellCoordHash> cells;
};

/** Where the ground of a world comes from. */
enum class WorldMode : uint8_t {
	/** Terrain files alone; the world ends where they end. */
	Handmade,
	/** A TerrainGenerator alone, in every direction. */
	Generated,
	/** Terrain files, surrounded by generated ground that bends to meet them. */
	Blended,
};

/** Resolution and look of generated tiles. Terrain files must share the resolution. */
struct WorldGround {
	/** A plain look: grass, dirt, rock and snow tints. */
	WorldGround();

	/** Height samples between tile borders. */
	uint32_t tileQuads = 256;
	/** Texels along a tile's splat map. */
	uint32_t splatSize = 129;
	/** Chunk layout, layers and shading; its samples and texels are unused. */
	format::TerrainFileData look;
};

/** Grows one palette prototype over every terrain cell. */
struct WorldFoliageRule {
	/** Index into the palette package (foliage.bird). */
	uint32_t prototype = 0;
	/** Distance at which cells of this rule load; keep it above the draw distance. */
	float loadRadius = 256.0f;
	FoliageScatterSettings scatter;
};

/**
 * Index of a streamed world directory:
 *
 *   world.bird.json              this manifest
 *   foliage.bird                 BFOL package with the foliage prototypes
 *   cells/<x>_<z>.terrain.bird   full-detail terrain tile
 *   cells/<x>_<z>.horizon.bird   the same tile, coarse, for the distance
 *   cells/<x>_<z>.foliage.bird   painted changes to the grown foliage
 *   cells/<x>_<z>.scene.bird     objects
 *   cells/<x>_<z>.large.bird     objects visible from far away
 *
 * File names follow from the coordinates, so a manifest cannot name files
 * outside its directory. Generated ground needs no files.
 */
struct WorldManifest {
	static constexpr const char* kFileName = "world.bird.json";
	static constexpr const char* kPaletteName = "foliage.bird";
	static constexpr const char* kTerrainSuffix = ".terrain.bird";
	static constexpr const char* kHorizonSuffix = ".horizon.bird";
	static constexpr const char* kFoliageSuffix = ".foliage.bird";
	static constexpr const char* kObjectsSuffix = ".scene.bird";
	static constexpr const char* kLargeObjectsSuffix = ".large.bird";

	WorldGrid grid;
	WorldLayerManifest terrain{768.0f, 1, {}};
	WorldLayerManifest horizon{4096.0f, 1, {}};
	WorldLayerManifest objects{384.0f, 1, {}};
	WorldLayerManifest largeObjects{1536.0f, 4, {}};
	std::vector<WorldFoliageRule> foliage;

	WorldMode mode = WorldMode::Handmade;
	/** Name in TerrainGeneratorRegistry, and what its factory receives. */
	std::string generator = "noise";
	JsonValue generatorParameters = JsonValue::object();
	/** Distance over which generated ground bends to meet terrain files, in meters. */
	float blendWidth = 128.0f;
	WorldGround ground;
	/**
	 * Radii of the coarse rings beyond the horizon, nearest first. Cells of a
	 * ring are four times as wide as those of the level before it.
	 */
	std::vector<float> ringRadii;

	/** Whether FoliageInteractors leave trails through the grass. */
	bool trample = false;

	/** The grid of a layer. */
	WorldGrid layerGrid(const WorldLayerManifest& layer) const {
		return {grid.origin, grid.cellSize * layer.cellScale};
	}

	/**
	 * Turns this into a world without end: adds generated ground (around the
	 * terrain files, when there are any) and rings reaching 16 km.
	 *
	 * @param parameters For the generator, as generatorParameters.
	 */
	void makeInfinite(const std::string& generatorName, JsonValue parameters);

	std::string toJson() const;

	/**
	 * @param source Name for error messages.
	 * @throws std::runtime_error on malformed JSON, an unknown version, or a
	 *         value out of range.
	 */
	static WorldManifest parse(const std::string& json, const std::string& source);

	/** Path of a cell's file inside a world directory. */
	static std::string cellPath(
			const std::string& directory, const CellCoord& coord, const char* suffix);
};

}  // namespace bird

#endif	// BIRD_WORLD_WORLDMANIFEST_H
