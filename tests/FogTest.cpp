#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

#include "renders/generic/Fog.h"
#include "scene/Scene.h"
#include "scene/components/FogVolumeComponent.h"
#include "serialization/SceneSerializer.h"

using namespace bird;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

WorldEnvironment foggy() {
	WorldEnvironment environment;
	environment.fogEnabled = true;
	environment.fogDensity = 0.002f;
	environment.fogHeightDensity = 0.05f;
	environment.fogHeight = 10.0f;
	environment.fogHeightFalloff = 8.0f;
	return environment;
}

/** Density at a height, as the documentation defines it. */
double densityAt(const FogUBOData& fog, double height) {
	const double above = std::max(height - fog.density.z, 0.0);
	return fog.density.x + fog.density.y * std::exp(-fog.density.w * above);
}

double summedDepth(const FogUBOData& fog, double eye, double slope, double from, double to) {
	constexpr int kSteps = 20000;
	const double step = (to - from) / kSteps;
	double sum = 0.0;
	for (int i = 0; i < kSteps; i++) {
		sum += densityAt(fog, eye + slope * (from + (i + 0.5) * step)) * step;
	}
	return sum;
}

fog::VolumeSnapshot volumeAt(const Vector3& position) {
	fog::VolumeSnapshot volume;
	volume.position = position;
	volume.halfSize = Vector3(2.0f);
	volume.density = 0.5f;
	return volume;
}

Frustum forwardFrustum() {
	return Frustum::fromViewProjection(glm::perspective(glm::radians(60.0f), 1.5f, 0.1f, 1000.0f));
}

}  // namespace

TEST(Fog, DepthMatchesNumericalSums) {
	const FogUBOData fog = fog::resolve(foggy(), {}, {});
	for (const float eye : {-20.0f, 9.0f, 10.0f, 14.0f, 60.0f}) {
		for (const float slope : {-1.0f, -0.4f, -0.001f, 0.0f, 0.0004f, 0.3f, 1.0f}) {
			for (const float from : {0.0f, 25.0f}) {
				const double expected = summedDepth(fog, eye, slope, from, 150.0);
				EXPECT_NEAR(fog::opticalDepth(fog, eye, slope, from, 150.0f), expected,
						expected * 2e-3 + 1e-4)
						<< "eye " << eye << " slope " << slope << " from " << from;
			}
		}
	}
	EXPECT_EQ(fog::opticalDepth(fog, 0.0f, 0.5f, 20.0f, 10.0f), 0.0f);
}

TEST(Fog, DepthStaysFiniteOverTheWholeWorld) {
	WorldEnvironment environment = foggy();
	environment.fogHeightFalloff = 0.0f;  // clamped, not divided by
	const FogUBOData fog = fog::resolve(environment, {}, {});
	for (const float slope : {-1.0f, 0.0f, 1.0f}) {
		const float depth = fog::opticalDepth(fog, 5000.0f, slope, 0.0f, 16000.0f);
		EXPECT_TRUE(std::isfinite(depth)) << slope;
		EXPECT_GE(depth, 0.0f);
	}
}

TEST(Fog, HeightIsExactFarFromTheOrigin) {
	WorldEnvironment environment = foggy();
	fog::FrameContext context;
	context.renderOrigin = WorldVector3(1.0e7, 2048.0, -1.0e7);
	environment.fogHeight = 2058.0f;
	EXPECT_FLOAT_EQ(fog::resolve(environment, {}, context).density.z, 10.0f);
}

TEST(Fog, NoisePatternIsContinuousWhereTheRenderOriginMoves) {
	WorldEnvironment environment = foggy();
	environment.volumetricFogNoise = 1.0f;
	environment.volumetricFogNoiseScale = 7.3f;
	const auto cellAt = [&](const WorldVector3& origin, const WorldVector3& position) {
		fog::FrameContext context;
		context.renderOrigin = origin;
		const FogUBOData fog = fog::resolve(environment, {}, context);
		return WorldVector3(fog.noiseOffset) + (position - origin) * double(fog.noise.y);
	};
	// The origin steps by its grid and also wraps at 65536 m.
	const WorldVector3 position(2050.0, 3.0, 65530.0);
	const WorldVector3 a = cellAt(WorldVector3(0.0, 0.0, 65536.0), position);
	const WorldVector3 b = cellAt(WorldVector3(2048.0, 0.0, 0.0), position);
	for (int axis = 0; axis < 3; axis++) {
		const double periods = (a[axis] - b[axis]) / 256.0;
		EXPECT_NEAR(periods, std::round(periods), 1e-4) << axis;
	}
}

TEST(Fog, DisabledFogIsAnEmptyBlock) {
	WorldEnvironment environment = foggy();
	environment.fogEnabled = false;
	EXPECT_FALSE(fog::isDrawn(environment));
	const FogUBOData fog = fog::resolve(environment, {}, {});
	EXPECT_EQ(fog.grid.w, 0.0f);
	EXPECT_EQ(fog.density.x, 0.0f);
	EXPECT_FALSE(WorldEnvironment().fogEnabled);
	environment.fogEnabled = true;
	EXPECT_TRUE(fog::isDrawn(environment));
	environment.debugView = 2;
	EXPECT_FALSE(fog::isDrawn(environment)) << "debug views show raw values";
}

TEST(Fog, InvalidSettingsNeverReachTheShader) {
	WorldEnvironment environment = foggy();
	for (float* value : {&environment.fogDensity, &environment.fogStart,
				 &environment.fogHeightDensity, &environment.fogHeight,
				 &environment.fogHeightFalloff, &environment.fogSunScattering,
				 &environment.fogAnisotropy, &environment.fogMaxOpacity, &environment.fogSkyAmount,
				 &environment.fogSkyBlend, &environment.volumetricFogDistance,
				 &environment.volumetricFogNoise, &environment.volumetricFogNoiseScale}) {
		*value = kNaN;
	}
	environment.fogColor = Vector3(kNaN, -1.0f, 0.5f);
	const FogUBOData fog = fog::resolve(environment, {}, {});
	const auto* numbers = reinterpret_cast<const float*>(&fog);
	for (size_t i = 0; i < sizeof(fog) / sizeof(float); i++) {
		EXPECT_TRUE(std::isfinite(numbers[i])) << "number " << i;
	}
	environment.fogDensity = -1.0f;
	environment.fogAnisotropy = 5.0f;
	EXPECT_EQ(fog::resolve(environment, {}, {}).density.x, 0.0f);
	EXPECT_FLOAT_EQ(fog::resolve(environment, {}, {}).shape.w, 0.9f);
}

TEST(Fog, TheBrightestDirectionalLightIsTheSun) {
	LightSnapshot lamp;
	lamp.type = LightType::Point;
	lamp.intensity = 100.0f;
	LightSnapshot moon;
	moon.type = LightType::Directional;
	moon.intensity = 0.1f;
	LightSnapshot sun = moon;
	sun.intensity = 3.0f;
	sun.direction = Vector3(0.0f, -2.0f, 0.0f);
	const FogUBOData fog = fog::resolve(foggy(), {lamp, moon, sun}, {});
	EXPECT_FLOAT_EQ(fog.sunColor.x, 3.0f * sun.color.x);
	EXPECT_FLOAT_EQ(fog.sunDirection.y, 1.0f);
	EXPECT_EQ(fog::resolve(foggy(), {lamp}, {}).sunColor.x, 0.0f);
}

TEST(Fog, SkyColorNeedsASky) {
	fog::FrameContext context;
	EXPECT_EQ(fog::resolve(foggy(), {}, context).color.w, 0.0f);
	context.hasSky = true;
	EXPECT_EQ(fog::resolve(foggy(), {}, context).color.w, 1.0f);
}

TEST(Fog, VolumetricFogIsOptInOnEmbeddedDevices) {
	WorldEnvironment environment = foggy();
	EXPECT_TRUE(fog::wantsVolumetric(environment, true, false));
	EXPECT_FALSE(fog::wantsVolumetric(environment, true, true));
	EXPECT_FALSE(fog::wantsVolumetric(environment, false, false));
	environment.volumetricFogMode = VolumetricFogMode::On;
	EXPECT_TRUE(fog::wantsVolumetric(environment, true, true));
	EXPECT_FALSE(fog::wantsVolumetric(environment, false, true));
	environment.volumetricFogMode = VolumetricFogMode::Off;
	EXPECT_FALSE(fog::wantsVolumetric(environment, true, false));
	environment.volumetricFogMode = VolumetricFogMode::On;
	environment.fogEnabled = false;
	EXPECT_FALSE(fog::wantsVolumetric(environment, true, false));
}

TEST(Fog, SlicesGrowAwayFromTheCamera) {
	EXPECT_EQ(fog::sliceDepth(0.0f, 64.0f, 128.0f), 0.0f);
	EXPECT_FLOAT_EQ(fog::sliceDepth(64.0f, 64.0f, 128.0f), 128.0f);
	float previous = 0.0f;
	for (float slice = 0.0f; slice < 64.0f; slice++) {
		const float size = fog::sliceDepth(slice + 1.0f, 64.0f, 128.0f) -
						   fog::sliceDepth(slice, 64.0f, 128.0f);
		EXPECT_GT(size, previous);
		previous = size;
	}
	const fog::GridSize medium = fog::gridSize(VolumetricFogQuality::Medium);
	EXPECT_EQ(fog::gridSize(static_cast<VolumetricFogQuality>(77)), medium);
	EXPECT_LT(fog::gridSize(VolumetricFogQuality::Low).depth, medium.depth);
	EXPECT_GT(fog::gridSize(VolumetricFogQuality::High).depth, medium.depth);
}

TEST(FogVolumes, KeepsTheNearestInView) {
	std::vector<fog::VolumeSnapshot> volumes;
	for (int i = 30; i > 0; i--) volumes.push_back(volumeAt(Vector3(0.0f, 0.0f, -4.0f * i)));
	volumes.push_back(volumeAt(Vector3(0.0f, 0.0f, 50.0f)));	// behind
	volumes.push_back(volumeAt(Vector3(0.0f, 0.0f, -500.0f)));	// beyond the range
	volumes.push_back(volumeAt(Vector3(0.0f, 0.0f, -1.0f)));
	volumes.back().density = 0.0f;
	const FogVolumesUBOData block =
			fog::buildVolumesBlock(volumes, Vector3(0.0f), forwardFrustum(), 128.0f);
	ASSERT_EQ(block.counts[0], static_cast<int32_t>(MAX_FOG_VOLUMES));
	EXPECT_FLOAT_EQ(block.volumes[0].worldToLocal[2].w, 4.0f);
	EXPECT_FLOAT_EQ(block.volumes[MAX_FOG_VOLUMES - 1].worldToLocal[2].w, 64.0f);
	EXPECT_EQ(fog::buildVolumesBlock({}, Vector3(0.0f), forwardFrustum(), 128.0f).counts[0], 0);
}

TEST(FogVolumes, TransformFollowsPositionAndRotation) {
	fog::VolumeSnapshot volume = volumeAt(Vector3(3.0f, 1.0f, -20.0f));
	volume.rotation = glm::angleAxis(glm::radians(90.0f), Vector3(0.0f, 1.0f, 0.0f));
	volume.sphere = true;
	const FogVolumesUBOData block =
			fog::buildVolumesBlock({volume}, Vector3(0.0f), forwardFrustum(), 128.0f);
	ASSERT_EQ(block.counts[0], 1);
	const Vector3 local(0.5f, 1.0f, -1.5f);
	const Vector4 world(volume.position + volume.rotation * local, 1.0f);
	for (int row = 0; row < 3; row++) {
		EXPECT_NEAR(glm::dot(block.volumes[0].worldToLocal[row], world), local[row], 1e-4f);
	}
	EXPECT_EQ(block.volumes[0].halfSizeShape.w, 1.0f);
	EXPECT_GT(block.volumes[0].params.x, 0.0f) << "softness divides in the shader";
}

TEST(FogVolumes, ComponentRejectsInvalidValues) {
	FogVolumeComponent volume;
	EXPECT_THROW(volume.setSize(Vector3(1.0f, 0.0f, 1.0f)), std::invalid_argument);
	EXPECT_THROW(volume.setSize(Vector3(kNaN)), std::invalid_argument);
	EXPECT_THROW(volume.setDensity(-0.1f), std::invalid_argument);
	EXPECT_THROW(volume.setDensity(kNaN), std::invalid_argument);
	EXPECT_THROW(volume.setColor(Vector3(-1.0f, 0.0f, 0.0f)), std::invalid_argument);
	EXPECT_THROW(volume.setEdgeSoftness(-1.0f), std::invalid_argument);
	EXPECT_THROW(volume.setHeightFalloff(kNaN), std::invalid_argument);
	EXPECT_THROW(volume.setShape(static_cast<FogVolumeShape>(9)), std::invalid_argument);
	EXPECT_EQ(volume.getSize(), Vector3(10.0f, 4.0f, 10.0f));
	EXPECT_EQ(volume.getDensity(), 0.1f);
}

TEST(FogVolumes, SurviveSavingAndLoading) {
	auto scene = _own_mk<Scene>();
	auto component = _own_mk<FogVolumeComponent>();
	component->setShape(FogVolumeShape::Sphere);
	component->setSize(Vector3(6.0f, 3.0f, 9.0f));
	component->setColor(Vector3(0.2f, 0.3f, 0.4f));
	component->setDensity(0.7f);
	component->setEdgeSoftness(2.5f);
	component->setHeightFalloff(1.5f);
	auto object = _own_mk<WorldObject>();
	object->setName("mist");
	object->addComponent(_mv(component));
	scene->addChild(_mv(object));

	std::string error;
	const auto loaded = SceneSerializer::deserializeSceneFromJson(
			SceneSerializer::serializeSceneToJson(scene.get()), &error);
	ASSERT_NE(loaded, nullptr) << error;
	ASSERT_EQ(loaded->getChildren().size(), 1u);
	auto& components = loaded->getChildren()[0]->getComponents();
	ASSERT_EQ(components.size(), 1u);
	const auto* volume = dynamic_cast<FogVolumeComponent*>(components[0].get());
	ASSERT_NE(volume, nullptr);
	EXPECT_EQ(volume->getShape(), FogVolumeShape::Sphere);
	EXPECT_EQ(volume->getSize(), Vector3(6.0f, 3.0f, 9.0f));
	EXPECT_EQ(volume->getColor(), Vector3(0.2f, 0.3f, 0.4f));
	EXPECT_EQ(volume->getDensity(), 0.7f);
	EXPECT_EQ(volume->getEdgeSoftness(), 2.5f);
	EXPECT_EQ(volume->getHeightFalloff(), 1.5f);
}

TEST(Fog, CameraSettingsSurviveSavingAndOlderFilesKeepTheDefaults) {
	auto scene = _own_mk<Scene>();
	auto camera = _own_mk<Camera>(320, 200);
	WorldEnvironment environment = foggy();
	environment.fogColor = Vector3(0.1f, 0.2f, 0.3f);
	environment.volumetricFogMode = VolumetricFogMode::On;
	environment.volumetricFogQuality = VolumetricFogQuality::High;
	environment.volumetricFogDistance = 77.0f;
	camera->setWorldEnvironment(environment);
	scene->addChild(_mv(camera));
	std::string json = SceneSerializer::serializeSceneToJson(scene.get());
	const auto load = [](const std::string& text) {
		std::string error;
		auto loaded = SceneSerializer::deserializeSceneFromJson(text, &error);
		if (!loaded) throw std::runtime_error(error);
		return static_cast<Camera*>(loaded->getChildren().at(0).get())->getWorldEnvironment();
	};
	const WorldEnvironment loaded = load(json);
	EXPECT_TRUE(loaded.fogEnabled);
	EXPECT_EQ(loaded.fogColor, environment.fogColor);
	EXPECT_EQ(loaded.fogHeightDensity, environment.fogHeightDensity);
	EXPECT_EQ(loaded.volumetricFogMode, VolumetricFogMode::On);
	EXPECT_EQ(loaded.volumetricFogQuality, VolumetricFogQuality::High);
	EXPECT_EQ(loaded.volumetricFogDistance, 77.0f);

	// A file from before fog existed has other names or none at all.
	for (const std::string name : {"\"fog", "\"volumetricFog"}) {
		for (size_t at = 0; (at = json.find(name, at)) != std::string::npos; at += 2) {
			json.insert(at + 1, "x");
		}
	}
	const WorldEnvironment older = load(json);
	EXPECT_FALSE(older.fogEnabled);
	EXPECT_EQ(older.fogDensity, WorldEnvironment().fogDensity);
	EXPECT_EQ(older.volumetricFogMode, VolumetricFogMode::Automatic);
}
