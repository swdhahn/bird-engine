#ifndef BIRD_FOG_VOLUME_COMPONENT_H
#define BIRD_FOG_VOLUME_COMPONENT_H

#include <cstdint>

#include "Component.h"

namespace bird {

/** Outline of a fog volume. */
enum class FogVolumeShape : uint8_t {
	Box = 0,
	/** An ellipsoid when the size differs per axis. */
	Sphere = 1
};

/**
 * Local fog, such as mist in a hollow or smoke in a room, centered on its
 * object and turned with it; the object's scale has no effect.
 *
 * Volumes appear only while volumetric fog runs (WorldEnvironment::fogEnabled
 * and volumetricFogMode), up to its distance from the camera. They add to the
 * camera's own fog, which may have no density at all. The nearest 16 in view
 * are drawn.
 */
class FogVolumeComponent : public Component {
   public:
	~FogVolumeComponent() override;
	void init() override;
	void deinit() override;

	void setShape(FogVolumeShape shape);
	FogVolumeShape getShape() const {
		return m_shape;
	}

	/**
	 * Full extent along each local axis in meters. Default 10, 4, 10.
	 * @throws std::invalid_argument unless every component is positive and finite.
	 */
	void setSize(const Vector3& size);
	const Vector3& getSize() const {
		return m_size;
	}

	/**
	 * Linear color by which the fog tints the light it scatters: white for
	 * mist, dark for smoke. Default white.
	 * @throws std::invalid_argument for negative or non-finite components.
	 */
	void setColor(const Vector3& color);
	const Vector3& getColor() const {
		return m_color;
	}

	/**
	 * Density per meter: light falls to about 37 % over 1 / density meters.
	 * Default 0.1.
	 * @throws std::invalid_argument when negative or not finite.
	 */
	void setDensity(float density);
	float getDensity() const {
		return m_density;
	}

	/**
	 * Distance in meters over which the fog thickens inward from the surface.
	 * Default 1.
	 * @throws std::invalid_argument when negative or not finite.
	 */
	void setEdgeSoftness(float meters);
	float getEdgeSoftness() const {
		return m_edgeSoftness;
	}

	/**
	 * Height in meters above the volume's floor over which density halves;
	 * 0 keeps the density even. Default 0.
	 * @throws std::invalid_argument when negative or not finite.
	 */
	void setHeightFalloff(float meters);
	float getHeightFalloff() const {
		return m_heightFalloff;
	}

   private:
	FogVolumeShape m_shape = FogVolumeShape::Box;
	Vector3 m_size{10.0f, 4.0f, 10.0f};
	Vector3 m_color{1.0f};
	float m_density = 0.1f;
	float m_edgeSoftness = 1.0f;
	float m_heightFalloff = 0.0f;
	bool m_registered = false;
};

}  // namespace bird

#endif	// BIRD_FOG_VOLUME_COMPONENT_H
