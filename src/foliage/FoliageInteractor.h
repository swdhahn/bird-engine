#ifndef BIRD_FOLIAGE_INTERACTOR_H
#define BIRD_FOLIAGE_INTERACTOR_H

#include <vector>

#include "../scene/components/Component.h"
#include "../util/Constants.h"
#include "../util/Math.h"

namespace bird {

/**
 * Makes its object push foliage aside: grass within the radius bends away
 * and springs back, and (when the FoliageSystem's trample map is enabled)
 * leaves a trail that recovers over time. Attach to players, NPCs and
 * vehicles.
 *
 * Interactors also activate foliage collision: solid foliage chunks within
 * the FoliageSystem's collision radius of an activating interactor (or the
 * camera) build their physics bodies.
 *
 * At most FOLIAGE_MAX_INTERACTORS interactors, nearest the camera first,
 * reach the shaders each frame.
 */
class FoliageInteractor : public Component {
   public:
	/**
	 * @param radius Influence radius in meters (> 0).
	 * @param strength Bend strength multiplier (>= 0).
	 * @throws std::invalid_argument for out-of-range values.
	 */
	explicit FoliageInteractor(float radius = 1.0f, float strength = 1.0f);
	~FoliageInteractor() override;

	void init() override;
	void deinit() override;

	/** @throws std::invalid_argument when radius <= 0. */
	void setRadius(float radius);
	float getRadius() const {
		return m_radius;
	}

	/** @throws std::invalid_argument when strength < 0. */
	void setStrength(float strength);
	float getStrength() const {
		return m_strength;
	}

	/** Offset from the object's origin to the sphere's center (default 0). */
	void setOffset(const Vector3& offset) {
		m_offset = offset;
	}
	const Vector3& getOffset() const {
		return m_offset;
	}

	/** Whether this interactor streams foliage collision around it (default true). */
	void setActivatesCollision(bool activates) {
		m_activatesCollision = activates;
	}
	bool getActivatesCollision() const {
		return m_activatesCollision;
	}

	/** World-space center of the sphere. */
	WorldVector3 getWorldCenter();

	/** Every initialized interactor (internal). */
	BIRD_NO_EXPORT static const std::vector<FoliageInteractor*>& all();

   private:
	float m_radius;
	float m_strength;
	Vector3 m_offset{0.0f};
	bool m_activatesCollision = true;
};

}  // namespace bird

#endif	// BIRD_FOLIAGE_INTERACTOR_H
