#ifndef BIRD_EDITOR_FOLIAGE_BRUSH_H
#define BIRD_EDITOR_FOLIAGE_BRUSH_H

#include <cstdint>
#include <optional>
#include <vector>

#include "../util/Math.h"

namespace bird {

class FoliageSystem;
class Scene;
class TerrainComponent;
class DebugDrawList;

/** Settings of the level editor's foliage paint and erase brush. */
struct FoliageBrushSettings {
	/** Prototype painted (an id of the scene's FoliageSystem). */
	uint32_t prototypeId = 0;
	/** Brush radius in meters. */
	float radius = 4.0f;
	/** Target density in instances per square meter. */
	float density = 2.0f;
	/** Fraction of the target density added per second held, in (0, 1]. */
	float flow = 0.5f;
	float minScale = 0.8f;
	float maxScale = 1.2f;
	/** Tilt toward the ground normal, in [0, 1]. */
	float groundAlignment = 0.6f;
};

/**
 * The level editor's foliage brush: paints instances of one prototype onto
 * a terrain, filling toward a target density, or erases them. Painting is
 * deterministic for a sequence of calls (a seeded generator), so tests and
 * replays repeat exactly. Foliage edits are not recorded on the undo stack.
 */
class FoliageBrush {
   public:
	FoliageBrush();

	FoliageBrushSettings& settings() {
		return m_settings;
	}
	const FoliageBrushSettings& settings() const {
		return m_settings;
	}

	/** Whether the editor routes viewport clicks to the brush (toggle: B). */
	void setActive(bool active) {
		m_active = active;
	}
	bool isActive() const {
		return m_active;
	}

	/**
	 * Adds instances within the brush around a ground point, at most what
	 * brings the disc's density up to the target, scaled by flow and time.
	 * @param terrain Ground for heights and normals.
	 * @param center Brush center (Y ignored).
	 * @param deltaSeconds Time the brush was held this frame.
	 * @return Instances added.
	 * @throws std::out_of_range when the prototype id is unknown.
	 */
	uint32_t paint(FoliageSystem& foliage, const TerrainComponent& terrain,
			const WorldVector3& center, float deltaSeconds);

	/** A foliage system and the ground it grows on. */
	struct Target {
		FoliageSystem* foliage;
		const TerrainComponent* terrain;
	};
	/** As above over adjoining world tiles, each point going to the tile under it. */
	uint32_t paint(
			const std::vector<Target>& targets, const WorldVector3& center, float deltaSeconds);

	/** Removes the prototype's instances within the brush. @return Instances removed. */
	uint32_t erase(FoliageSystem& foliage, const WorldVector3& center);

	/** Draws the brush outline on the ground. */
	void drawOutline(DebugDrawList& draw, const TerrainComponent& terrain,
			const WorldVector3& center, bool erasing) const;

	/** First TerrainComponent in a scene tree, or null. */
	static TerrainComponent* findTerrain(Scene* root);

   private:
	float nextUnit();

	FoliageBrushSettings m_settings;
	bool m_active = false;
	uint32_t m_state = 0x9E3779B9u;
	float m_carry = 0.0f;
};

}  // namespace bird

#endif	// BIRD_EDITOR_FOLIAGE_BRUSH_H
