#ifndef BIRD_WORLD_STREAMEDWORLD_H
#define BIRD_WORLD_STREAMEDWORLD_H

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "WorldManifest.h"
#include "WorldStreamer.h"

namespace bird {

class FoliageCellLoader;
class FoliagePrototype;
class FoliageSystem;
class GroundColorMap;
class TerrainHorizonMap;
class ObjectCellLoader;
class ObjectResidents;
class ShaderMaterial;
class TerrainComponent;
class TerrainTileSet;
class TerrainTileSource;
class Texture;
struct HeightFieldHit;

/** One loaded ground tile and the foliage system that grows a prototype on it. */
struct BIRD_NO_EXPORT FoliageTile {
	TerrainComponent* terrain = nullptr;
	FoliageSystem* foliage = nullptr;
	/** Layer and cell, for markFoliageEdited(). */
	uint32_t layer = 0;
	CellCoord cell;
};

/**
 * An open world read from a directory (see WorldManifest) and streamed around
 * the StreamingSources: terrain with a coarse horizon, foliage grown on it,
 * and objects. The terrain comes from files, from a TerrainGenerator, or from
 * files surrounded by generated ground; the last two have no end. Attach it to the root scene.
 * Objects of the root scene itself are always loaded: keep the player, camera and sun there.
 */
class StreamedWorld : public WorldStreamer {
   public:
	/**
	 * @param directory Directory holding world.bird.json.
	 * @throws std::runtime_error when the manifest or the foliage palette is
	 *         missing or malformed, or names an unknown terrain generator.
	 */
	explicit StreamedWorld(const std::string& directory);
	/** @param workerThreads 0 loads on the main thread, one cell per frame. */
	BIRD_NO_EXPORT StreamedWorld(const std::string& directory, uint32_t workerThreads);
	~StreamedWorld() override;

	void init() override;
	void deinit() override;

	const std::string& getDirectory() const {
		return m_directory;
	}
	BIRD_NO_EXPORT const WorldManifest& getManifest() const {
		return m_manifest;
	}

	/**
	 * Grows prototypes made at run time over the ground, on worker threads:
	 * rule i scatters prototype i. For plants the world directory's palette
	 * cannot hold, such as those built from in-memory meshes. They are not
	 * saved, and a terrain generator's foliageDensity() receives i.
	 *
	 * @param loadRadius Distance at which cells load; keep it above the draw
	 *        distance of every prototype.
	 * @return The layer's index, for getCellScene(); the prototype ids of each
	 *         cell's FoliageSystem equal i.
	 * @throws std::invalid_argument for empty or unequal lists, a null
	 *         prototype, or a radius that is not positive.
	 */
	uint32_t growFoliage(const std::vector<_ref<FoliagePrototype>>& prototypes,
			const std::vector<FoliageScatterSettings>& rules, float loadRadius);

	/** Full-detail terrain under a position, or null while it is not loaded. */
	TerrainComponent* getTerrainAt(const WorldVector3& position) const;
	/**
	 * Height of the ground at a world XZ position, loaded or not: for spawn
	 * points and placement. An unloaded tile is read or generated first, which
	 * takes some milliseconds.
	 * @throws std::out_of_range where a handmade world has no terrain.
	 */
	double getGroundHeight(double worldX, double worldZ) const;
	/**
	 * Number of the landscape at a world XZ position, loaded or not, as the
	 * world's generator tells them apart (see TerrainGenerator::biomeAt()); -1
	 * where it names none, and in a handmade world.
	 */
	int32_t getBiome(double worldX, double worldZ) const;
	/**
	 * Height of the water at a world XZ position, or that it would have if the
	 * ground were lower: ground below this height lies under water. Minus
	 * infinity in a world without water.
	 */
	double getWaterLevel(double worldX, double worldZ) const;
	/**
	 * getWaterLevel() plus the swell of the sea as it is drawn now (see
	 * waveHeight() in WaterWaves.h), for swimming and floating things.
	 */
	double getWaterSurface(double worldX, double worldZ) const;
	/**
	 * The river at a world XZ position, for things that ride on it: x meters
	 * downstream, y meters from the middle, z the angle in radians from +X
	 * toward +Z in which it runs (see RiverPlace), w its speed in m/s. The
	 * speed is 0 on lakes, at sea and far from water.
	 */
	Vector4 getRiverPlace(double worldX, double worldZ) const;
	/**
	 * What all water is drawn with, whose parameters tell of the stones in
	 * rivers (see water.frag); null in a world without water. The world owns
	 * it.
	 */
	ShaderMaterial* getWaterMaterial() const;
	/**
	 * Map of the colors that the world's generator gives the ground, for
	 * plants whose feet match it (see TerrainGenerator::groundColorsAt()). It
	 * repeats, and holds the ground within the horizon's load radius.
	 *
	 * @param layer 0 grass, 1 soil.
	 * @return Null in a world whose layers have one color everywhere.
	 * @throws std::out_of_range for another layer.
	 */
	_ref<Texture> getGroundColorMap(uint32_t layer) const;
	/**
	 * Where getGroundColorMap() lies: x is 1 / its width in meters, y and z the
	 * world X and Z where one of its repeats begins. Zero without a map.
	 */
	Vector4 getGroundColorPlacement() const;
	/**
	 * The ground as the terrain and foliage layers see it, for CellLoaders of
	 * the game's own (see addLayer()). Any thread.
	 */
	BIRD_NO_EXPORT const std::shared_ptr<const TerrainTileSource>& getTerrainSource() const {
		return m_source;
	}
	/** Nearest hit on the loaded full-detail terrain. O(tiles). */
	BIRD_NO_EXPORT std::optional<HeightFieldHit> raycastTerrain(
			const WorldVector3& origin, const Vector3& direction, float maxDistance) const;

	/** Loaded tiles that a disc touches and that grow a prototype. */
	BIRD_NO_EXPORT std::vector<FoliageTile> foliageTilesNear(
			const WorldVector3& center, float radius, uint32_t prototype) const;
	/** Keeps an edited tile loaded until save() has written it. */
	BIRD_NO_EXPORT void markFoliageEdited(const FoliageTile& tile);
	/** Keeps the cell an object streams with loaded until save(). */
	void markObjectEdited(WorldObject* object);

	/**
	 * Writes edited foliage, and every loaded streamed object into the file of
	 * the cell it is in now.
	 * @throws std::runtime_error when a file cannot be read or written; files
	 *         are replaced whole, never left half written.
	 */
	void save();

	/**
	 * Moves an object of the owner scene into the streamed world and saves.
	 * From then on it loads and unloads with its cell.
	 * @throws std::invalid_argument unless it is a child of the owner scene.
	 */
	void streamObject(WorldObject* object);
	/** As streamObject(), for many objects at once. */
	BIRD_NO_EXPORT void streamObjects(const std::vector<WorldObject*>& objects);

   private:
	struct FoliageLayer {
		uint32_t layer;
		const FoliageCellLoader* loader;
	};
	struct ObjectLayer {
		uint32_t layer;
		ObjectCellLoader* loader;
		std::shared_ptr<ObjectResidents> residents;
		WorldLayerManifest* manifest;
		const char* suffix;
	};

	void addTerrainLayers();
	void addWaterLayer();
	void addFoliageLayers();
	void addObjectLayer(const char* name, WorldLayerManifest& manifest, const char* suffix);
	void saveFoliage();
	void saveObjects(const std::vector<WorldObject*>& added);
	const ObjectLayer& layerFor(WorldObject& object) const;

	std::string m_directory;
	WorldManifest m_manifest;
	std::shared_ptr<const TerrainTileSource> m_source;
	std::shared_ptr<TerrainTileSet> m_tiles;
	/** Null where the generator has no ground colors. */
	std::shared_ptr<GroundColorMap> m_groundColors;
	/** Null where the world has no generator. */
	std::shared_ptr<TerrainHorizonMap> m_horizons;
	std::vector<FoliageLayer> m_foliage;
	std::vector<ObjectLayer> m_objects;
	std::shared_ptr<ShaderMaterial> m_waterMaterial;
	/** Pinned (layer, x, z) cells with unsaved changes. */
	std::set<std::pair<uint32_t, std::pair<int32_t, int32_t>>> m_editedFoliage;
	std::set<std::pair<uint32_t, std::pair<int32_t, int32_t>>> m_editedObjects;
};

}  // namespace bird

#endif	// BIRD_WORLD_STREAMEDWORLD_H
