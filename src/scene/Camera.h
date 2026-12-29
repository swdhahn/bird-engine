//
// Created by Seth Hahn on 10/5/23.
//

#ifndef BIRD_CAMERA_H
#define BIRD_CAMERA_H

#include <cstdint>
#include <memory>

#include "../util/Math.h"
#include "WorldObject.h"

namespace bird {

class EnvironmentMap;

/** Whether volumetric fog runs while WorldEnvironment::fogEnabled is set. */
enum class VolumetricFogMode : uint8_t {
	/** On for desktop, off for Android and web. */
	Automatic = 0,
	Off = 1,
	/** On wherever the device can. */
	On = 2
};

/** Cells of the volumetric fog grid: finer fog costs more GPU time. */
enum class VolumetricFogQuality : uint8_t { Low = 0, Medium = 1, High = 2 };

/**
 * Environmental rendering settings associated with a camera view,
 * including viewport clear color, ambient fallback, IBL environment map,
 * skybox toggle, exposure, and G-buffer debug visualization.
 */
class WorldEnvironment {
   public:
	/** Background color in linear HDR space, shown when no skybox is rendered. */
	Vector3 clearColor;
	/** Uniform ambient light color (linear), used when environmentMap is null. */
	Vector3 ambientColor;
	/** Ambient light multiplier, used when environmentMap is null. */
	float ambientIntensity;
	/** Linear exposure multiplier applied before tone mapping. */
	float exposure;
	/**
	 * G-buffer debug visualization: 0 final image, 1 albedo, 2 normals,
	 * 3 roughness/metallic, 4 linear depth, 5 directional shadow atlas,
	 * 6 local shadow atlas.
	 */
	int debugView;
	/**
	 * Optional precomputed IBL environment (skybox + diffuse irradiance +
	 * specular prefilter cubemaps). When non-null, replaces flat ambient
	 * lighting with physically-based IBL in deferred and forward passes.
	 */
	std::shared_ptr<EnvironmentMap> environmentMap;
	/**
	 * Multiplier applied to diffuse + specular IBL contribution (>= 0).
	 * Set to 0.0f to keep the skybox visible while disabling IBL shading.
	 */
	float iblIntensity;
	/**
	 * When true and environmentMap is non-null, renders the environment
	 * cubemap as a background skybox before the forward transparency pass.
	 */
	bool renderSkybox;
	/**
	 * Distance in metres covered by directional (sun) shadows; cascades
	 * spread over this range, so shorter distances give sharper shadows.
	 * Clamped to [1, far plane] when rendering. Default 120.
	 */
	float shadowDistance;
	/**
	 * Whether hills of a StreamedWorld hide the sun from the land behind them,
	 * at any distance and even from lights that cast no shadow. Costs a few
	 * texture reads per pixel. Default true.
	 */
	bool terrainShadows;
	/**
	 * How much of the sky light the hills of a StreamedWorld take from the
	 * valleys between them: 0 none, 1 as much as the hills hide of the sky.
	 * Clamped to [0, 1] when rendering. Default 1.
	 */
	float terrainOcclusion;
	/**
	 * Size of the 3D image relative to the window, per axis: the world is
	 * drawn larger and averaged down, which smooths thin and distant
	 * geometry. 1 takes one sample per pixel, 2 takes four. Clamped to
	 * [1, 2] when rendering; the UI is always drawn at window size.
	 * Default 1. Ignored while renderHeight is set.
	 */
	float renderScale;
	/**
	 * Fixed height of the 3D image in pixels, such as 1080; the width follows
	 * the window's aspect ratio. A smaller image than the window is stretched
	 * to it, which is cheaper on high-density displays; a larger one is
	 * averaged down (at most twice the window per axis). The UI is always
	 * drawn at window size. 0 uses renderScale instead. Default 0.
	 */
	uint32_t renderHeight;
	/**
	 * Direction the wind blows toward (horizontal; normalized when used).
	 * Drives every foliage vertex hook (grassSway, treeSway). Default +X.
	 */
	Vector3 windDirection;
	/** Steady wind strength in [0, 2]; 0 is calm. Default 0.5. */
	float windStrength;
	/** Extra strength gusts add at their peak. Default 0.5. */
	float windGustStrength;
	/** Size of gust fronts in meters. Default 25. */
	float windGustScale;
	/** Speed gust fronts travel downwind, in m/s. Default 6. */
	float windGustSpeed;
	/** Small, fast, direction-less motion in [0, 1]. Default 0.2. */
	float windTurbulence;
	/**
	 * Draws fog. Off by default. Values below that are out of range or not
	 * finite are clamped or ignored when rendering.
	 */
	bool fogEnabled;
	/** Linear color of the ambient light fog scatters. */
	Vector3 fogColor;
	/**
	 * From 0, fogColor alone, to 1, the color of the sky behind, into which
	 * distant ground then melts. Needs an environmentMap. Default 1.
	 */
	float fogSkyBlend;
	/**
	 * Even haze, as density per meter: light falls to about 37 % over
	 * 1 / fogDensity meters. Default 0.0005.
	 */
	float fogDensity;
	/** Distance from the camera within which the air stays clear. Default 0. */
	float fogStart;
	/** Density added at fogHeight and below. Default 0. */
	float fogHeightDensity;
	/** World height above which the added fog thins. Default 0. */
	float fogHeight;
	/** Meters above fogHeight over which the added fog halves. Default 20. */
	float fogHeightFalloff;
	/** Strength of directional light scattered by fog. Default 1. */
	float fogSunScattering;
	/**
	 * How strongly fog glows around lights, in [-0.9, 0.9]: 0 scatters
	 * evenly, higher values forward. Default 0.6.
	 */
	float fogAnisotropy;
	/** Most of the background that fog may hide, in [0, 1]. Default 1. */
	float fogMaxOpacity;
	/**
	 * Share of the fog beyond volumetricFogDistance that covers the sky, in
	 * [0, 1]. Default 0.3.
	 */
	float fogSkyAmount;
	/** Light shafts, shadows and lamps in the fog, and FogVolumeComponents. */
	VolumetricFogMode volumetricFogMode;
	/** Default Medium. */
	VolumetricFogQuality volumetricFogQuality;
	/**
	 * Depth in meters that volumetric fog covers, in [1, 2000]; simple fog
	 * continues beyond. Sun shadows reach only to shadowDistance. Default 128.
	 */
	float volumetricFogDistance;
	/** Patchiness of volumetric fog, in [0, 1]; wind moves it. Default 0. */
	float volumetricFogNoise;
	/** Approximate size of the patches in meters, in [0.5, 256]. Default 12. */
	float volumetricFogNoiseScale;

	WorldEnvironment()
		: clearColor(0, 0, 0),
		  ambientColor(0.6f, 0.7f, 0.9f),
		  ambientIntensity(0.15f),
		  exposure(1.0f),
		  debugView(0),
		  environmentMap(nullptr),
		  iblIntensity(1.0f),
		  renderSkybox(true),
		  shadowDistance(120.0f),
		  terrainShadows(true),
		  terrainOcclusion(1.0f),
		  renderScale(1.0f),
		  renderHeight(0),
		  windDirection(1.0f, 0.0f, 0.0f),
		  windStrength(0.5f),
		  windGustStrength(0.5f),
		  windGustScale(25.0f),
		  windGustSpeed(6.0f),
		  windTurbulence(0.2f),
		  fogEnabled(false),
		  fogColor(0.5f, 0.6f, 0.7f),
		  fogSkyBlend(1.0f),
		  fogDensity(0.0005f),
		  fogStart(0.0f),
		  fogHeightDensity(0.0f),
		  fogHeight(0.0f),
		  fogHeightFalloff(20.0f),
		  fogSunScattering(1.0f),
		  fogAnisotropy(0.6f),
		  fogMaxOpacity(1.0f),
		  fogSkyAmount(0.3f),
		  volumetricFogMode(VolumetricFogMode::Automatic),
		  volumetricFogQuality(VolumetricFogQuality::Medium),
		  volumetricFogDistance(128.0f),
		  volumetricFogNoise(0.0f),
		  volumetricFogNoiseScale(12.0f) {}
};

/**
 * 3D perspective camera entity.
 *
 * Inherits from WorldObject to allow spatial positioning and rotation within
 * the scene tree. Computes the 3D perspective projection matrix (default
 * vertical FOV 70°, near 0.1, far 1000.0; all adjustable at runtime) and
 * supplies view matrix data to shaders.
 */
class Camera : public WorldObject {
	BIRD_OBJECT(CAMERA)
   public:
	/**
	 * Creates a perspective camera configured for the given render target dimensions.
	 * @param width Viewport width in pixels (must be non-zero).
	 * @param height Viewport height in pixels (must be non-zero).
	 */
	Camera(uint32_t width, uint32_t height);
	virtual ~Camera();

	/**
	 * Binds this camera as the active rendering camera in the graphics pipeline.
	 */
	void enable();

	const Matrix4& getPerspectiveMatrix() const;

	/**
	 * World-to-view matrix: the inverse of the camera's rigid transform
	 * (position and rotation; scale is ignored). The camera looks down its
	 * local -Z axis.
	 */
	Matrix4 getViewMatrix() const;
	/** View matrix for geometry expressed relative to a world position. */
	BIRD_NO_EXPORT Matrix4 getViewMatrix(const WorldVector3& origin) const;

	/**
	 * Rebuilds the projection matrix for a new viewport aspect ratio.
	 * @param width Render target width in pixels (must be > 0).
	 * @param height Render target height in pixels (must be > 0).
	 * @throws std::invalid_argument when either dimension is zero.
	 */
	void setViewportSize(uint32_t width, uint32_t height);

	void setWorldEnvironment(WorldEnvironment env);
	WorldEnvironment& getWorldEnvironment();

	/** Vertical field of view in radians. */
	float getFieldOfView() const { return m_fieldOfView; }
	/** Vertical field of view in degrees. */
	float getFieldOfViewDegrees() const;
	/**
	 * Sets the vertical field of view and rebuilds the projection.
	 * @param radians Angle in (0, pi).
	 * @throws std::invalid_argument outside that range or when not finite.
	 */
	void setFieldOfView(float radians);
	/** Degree convenience for setFieldOfView; range (0, 180). */
	void setFieldOfViewDegrees(float degrees);

	float getNearPlane() const { return m_nearPlane; }
	float getFarPlane() const { return m_farPlane; }
	/**
	 * Sets the clip planes and rebuilds the projection.
	 * @throws std::invalid_argument unless 0 < nearPlane < farPlane, finite.
	 */
	void setClipPlanes(float nearPlane, float farPlane);

	/** Render target size in pixels, as last given to setViewportSize. */
	uint32_t getViewportWidth() const { return m_viewportWidth; }
	uint32_t getViewportHeight() const { return m_viewportHeight; }

	/**
	 * Eye position used by getViewMatrix (rays start here).
	 */
	WorldVector3 getEyePosition() const;

	/**
	 * Projects a world point into normalized viewport coordinates.
	 *
	 * @return x, y in [0, 1] from the top-left corner when the point is in
	 *         view (outside that range when off-screen), z = distance in
	 *         front of the camera in metres (negative when behind it).
	 *         Multiply x, y by the UI viewport size to place HUD elements.
	 */
	Vector3 worldToViewport(const WorldVector3& world) const;
	/**
	 * worldToViewport scaled to this camera's render target pixels.
	 */
	Vector3 worldToScreen(const WorldVector3& world) const;
	/**
	 * True when the point lies in front of the camera, between the clip
	 * planes, and inside the viewport.
	 */
	bool isOnScreen(const WorldVector3& world) const;
	/**
	 * Unit world-space direction of the ray through a normalized viewport
	 * point (top-left origin), starting at getEyePosition(). Use it for
	 * picking and aiming.
	 */
	Vector3 viewportToWorldDirection(const Vector2& viewport) const;

   protected:
	WorldEnvironment m_env;

   private:
	void rebuildProjection();

	static constexpr float kDefaultFieldOfView =
		70.0f * 3.14159265358979f / 180.0f;
	float m_fieldOfView = kDefaultFieldOfView;
	float m_nearPlane = 0.1f;
	float m_farPlane = 1000.0f;
	uint32_t m_viewportWidth = 1;
	uint32_t m_viewportHeight = 1;

	Matrix4 m_perspectiveMatrix;
};
}  // namespace bird

#endif	// BIRD_CAMERA_H
