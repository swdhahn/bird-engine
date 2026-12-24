#ifndef BIRD_TERRAIN_TERRAINGENERATOR_H
#define BIRD_TERRAIN_TERRAINGENERATOR_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../util/Math.h"
#include "TerrainNoise.h"
#include "TerrainSplatMap.h"

namespace bird {

class JsonValue;

/** World X and Z. */
using WorldVector2 = glm::dvec2;

/** One point of the generated ground. */
struct TerrainSurfacePoint {
	WorldVector2 position{0.0};
	/** Relative to the height of the world grid's origin, as generated heights are. */
	float height = 0.0f;
	Vector3 normal{0.0f, 1.0f, 0.0f};

	/** Degrees from horizontal. */
	float slopeDegrees() const;
};

/**
 * Colors of the ground's first two layers at one place, red, green and blue
 * from 0 to 1 as in a picture (sRGB).
 */
struct GroundColors {
	Vector3 grass{0.485f, 0.62f, 0.366f};
	Vector3 soil{0.636f, 0.557f, 0.45f};
};

/** A place given by the river it lies in or beside. */
struct RiverPlace {
	/** Meters downstream, counted from any one point, and continuous where rivers meet. */
	float along = 0.0f;
	/** Meters from the middle of the river, positive toward (-heading.y, heading.x). */
	float across = 0.0f;
	/** Unit vector along world X and Z in which the river runs; zero where there is none. */
	Vector2 heading{0.0f};
};

/** Water at one point of the generated ground. */
struct WaterSurface {
	/** Relative to the height of the world grid's origin. Ground below this is under water. */
	float level = 0.0f;
	/** Where the water runs, along world X and Z, in meters per second. */
	Vector2 current{0.0f};
	/** 1 at sea, 0 in rivers and lakes, between them at a river's mouth. */
	float sea = 1.0f;
	/** Lets patterns follow the bends of a river. */
	RiverPlace river;
};

/**
 * Invents the ground of a streamed world. Games derive from this class and
 * register their generator with TerrainGeneratorRegistry.
 *
 * Every result must depend on nothing but the arguments and the generator's
 * own settings, fixed at construction. Neighboring tiles then agree along
 * their border, and a tile looks the same on every visit. All member
 * functions run on several worker threads at once.
 */
class TerrainGenerator {
   public:
	using GroundRules = std::array<TerrainSplatRule, TerrainSplatMap::kLayerCount>;

	/** Starts with grass, dirt, rock and snow rules for layers 0 to 3. */
	TerrainGenerator();
	virtual ~TerrainGenerator();

	/**
	 * Ground heights in meters, relative to the world grid's origin.
	 *
	 * @param positions World positions, count of them.
	 * @param out Receives one finite height per position.
	 */
	virtual void heights(const WorldVector2* positions, size_t count, float* out) const = 0;

	/** Weights of the four ground layers. By default the ground rules decide. */
	virtual Vector4 groundWeights(const TerrainSurfacePoint& point) const;

	/**
	 * Share, in [0, 1], of the plants of a foliage rule that grow here, on top
	 * of the rule's own conditions. By default all of them.
	 *
	 * @param prototype Palette index the rule grows.
	 */
	virtual float foliageDensity(uint32_t prototype, const TerrainSurfacePoint& point) const;

	/**
	 * Number of the landscape here, for a game to choose plants and creatures by;
	 * -1 where none applies. By default always -1.
	 */
	virtual int32_t biomeAt(const WorldVector2& position) const;

	/**
	 * Whether groundColorsAt() replaces the tints of the first two ground
	 * layers. By default not.
	 */
	virtual bool hasGroundColors() const;
	/** Colors of the ground here. They must change slowly, over tens of meters. */
	virtual GroundColors groundColorsAt(const WorldVector2& position) const;

	/** Whether this land has seas, lakes or rivers. By default not. */
	virtual bool hasWater() const;
	/** The water here, or that would be here if the ground were lower. */
	virtual WaterSurface waterSurfaceAt(const WorldVector2& position) const;
	/** Whether a river or lake may touch a rectangle: its water is drawn finely. */
	virtual bool hasInlandWater(const WorldVector2& low, const WorldVector2& high) const;

	/** Heights and slopes at which each layer appears. Set before the world uses this. */
	void setGroundRules(const GroundRules& rules);
	const GroundRules& getGroundRules() const {
		return m_rules;
	}

   private:
	GroundRules m_rules;
};

/**
 * Highlands among the hills: where a slow noise passes a threshold, the ground
 * rises. Everywhere else it stays as it was.
 */
struct TerrainMountains {
	/** Selects where mountains stand. Its amplitude is 1 and its base height 0. */
	TerrainNoiseSettings noise;
	/** Height added where the noise reaches `full`, in meters. */
	float height = 60.0f;
	/** Noise value, in [-1, 1], where the ground begins to rise. */
	float start = 0.1f;
	/** Noise value where the ground has risen by `height`; above `start`. */
	float full = 0.45f;
};

/** Rolling ground from TerrainNoise. Registered as "noise". */
class NoiseTerrainGenerator : public TerrainGenerator {
   public:
	/** @throws std::invalid_argument on out-of-range settings. */
	explicit NoiseTerrainGenerator(const TerrainNoiseSettings& settings);

	/**
	 * Raises mountains. Set before the world uses this.
	 * @throws std::invalid_argument on out-of-range settings.
	 */
	void setMountains(TerrainMountains mountains);

	void heights(const WorldVector2* positions, size_t count, float* out) const override;

   private:
	TerrainNoise m_noise;
	TerrainMountains m_mountains;
	/** Empty without mountains. */
	std::optional<TerrainNoise> m_mountainNoise;
};

/**
 * Generators by the name a world manifest stores. Register a game's generators
 * before opening its worlds. Main thread.
 */
namespace TerrainGeneratorRegistry {

/**
 * Builds a generator from the manifest's parameters, a JSON object.
 * Throws when a parameter is invalid.
 */
using Factory = std::function<std::unique_ptr<TerrainGenerator>(const JsonValue& parameters)>;

/**
 * Registers a generator, replacing one of the same name.
 * @throws std::invalid_argument for an empty name or factory.
 */
void add(const std::string& name, Factory factory);

/**
 * @throws std::runtime_error for an unknown name (the message lists the known
 *         ones), or when the factory rejects the parameters.
 */
std::unique_ptr<TerrainGenerator> create(const std::string& name, const JsonValue& parameters);

}  // namespace TerrainGeneratorRegistry

}  // namespace bird

#endif	// BIRD_TERRAIN_TERRAINGENERATOR_H
