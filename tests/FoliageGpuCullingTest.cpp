#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "GLTestContext.h"
#include "foliage/FoliageCulling.h"
#include "foliage/FoliagePrototype.h"
#include "foliage/FoliageSystem.h"
#include "renders/generic/Material.h"
#include "renders/generic/MeshArrays.h"
#include "renders/opengl/GLBuffer.h"
#include "renders/opengl/GLCapabilities.h"
#include "renders/opengl/GLFoliageCuller.h"

namespace {

using namespace bird;

/** What foliage_main.glsl fades out, computed as foliage_cull.comp should. */
bool vertexShaderHides(const FoliageInstance& instance, const FoliageDraw& draw,
		const Vector3& camera, const FoliagePrototype& prototype) {
	const auto smooth = [](float a, float b, float x) {
		const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	};
	const float distance = glm::length(instance.position - camera);
	const float kept = foliage::densityAt(distance, prototype.getDensityStart(),
			prototype.getDensityEnd(), prototype.getDensityFloor());
	if (1.0f - smooth(kept - prototype.getDensityFadeWidth(), kept, instance.rank) <= 0.0f) {
		return true;
	}
	return distance >= draw.bandFar ||
		   (draw.bandNear > 0.0f && distance <= draw.bandNear - prototype.getCrossfadeWidth());
}

}  // namespace

TEST(FoliageGpuCulling, KeepsWhatTheInstancedPathShows) {
	const GLTestContext context;
	if (!context.available()) GTEST_SKIP() << "no OpenGL context: " << context.error();
	if (!gl::GLCapabilities::current().gpuCulling ||
			!std::filesystem::exists("assets/shaders/foliage_cull.comp.bird")) {
		GTEST_SKIP() << "needs OpenGL 4.6 and baked shaders";
	}
	{
		// A plain unit triangle has bounds, so spheres have a known size.
		auto prototype = FoliagePrototype::fromMeshes(
				{createMeshFromArrays({-0.5f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f},
						{0, 1, 2}, std::make_shared<Material>())});
		prototype->setDensityFalloff(20.0f, 70.0f, 0.35f);
		prototype->setMaxDrawDistance(90.0f);
		FoliageSystem system;
		const uint32_t id = system.addPrototype(prototype);
		std::vector<FoliageInstance> instances;
		for (uint32_t i = 0; i < 20000; i++) {
			FoliageInstance instance;
			instance.position =
					Vector3(float(i % 160) - 80.0f, 0.0f, float(i / 160) * 1.3f - 80.0f);
			instance.rotation = glm::angleAxis(0.1f * float(i), Vector3(0.0f, 1.0f, 0.0f));
			instance.scale = 0.5f + float(i % 7) * 0.25f;
			instance.rank = float((i * 7919u) % 20000u) / 20000.0f;
			instance.id = i;
			instances.push_back(instance);
		}
		system.insertInstances(id, instances);
		std::vector<FoliageInstanceGpu> records = system.gpuInstances(id);
		gl::GLBuffer buffer(static_cast<BufferMode>(BUFFER_STAGED | BUFFER_ARRAY), records.data(),
				records.size(), sizeof(FoliageInstanceGpu));
		buffer.initialize();

		gl::GLFoliageCuller culler;
		for (const float yaw : {0.0f, 0.9f, 2.5f}) {
			FoliageView view;
			view.cameraPosition = Vector3(3.0f, 2.0f, 5.0f);
			const Vector3 forward(std::sin(yaw), -0.1f, -std::cos(yaw));
			view.frustum = Frustum::fromViewProjection(
					glm::perspective(glm::radians(60.0f), 1.5f, 0.1f, 500.0f) *
					glm::lookAt(view.cameraPosition, view.cameraPosition + forward,
							Vector3(0.0f, 1.0f, 0.0f)));
			view.projectionScale = 1.0f / std::tan(glm::radians(30.0f));
			std::vector<FoliageDraw> draws;
			system.buildDrawList(view, {}, draws, nullptr);
			ASSERT_FALSE(draws.empty());

			gl::FoliageCullRun run;
			run.instanceBuffer = buffer.id();
			run.draws = draws.data();
			run.drawCount = draws.size();
			run.indexCounts = {3, 6};
			run.frustum = view.frustum;
			run.cameraPosition = view.cameraPosition;
			run.lodBand = Vector4(draws[0].bandNear, draws[0].bandFar,
					prototype->getCrossfadeWidth(), prototype->getSwayAmplitude());
			run.density = Vector4(prototype->getDensityStart(), prototype->getDensityEnd(),
					prototype->getDensityFloor(), prototype->getDensityFadeWidth());
			run.sphere =
					Vector4(prototype->getLocalBounds().center(), prototype->getBoundingRadius());
			culler.beginFrame();
			culler.beginView();
			const size_t index = culler.add(run);
			culler.dispatch();
			std::vector<uint32_t> kept = culler.readVisibleIds(index);
			std::sort(kept.begin(), kept.end());
			EXPECT_EQ(std::adjacent_find(kept.begin(), kept.end()), kept.end()) << "drawn twice";

			uint32_t submitted = 0;
			uint32_t expected = 0;
			for (const FoliageDraw& draw : draws) {
				for (uint32_t i = 0; i < draw.instanceCount; i++) {
					const uint32_t instanceId = records[draw.firstInstance + i].id;
					const FoliageInstance& instance = instances[instanceId];
					submitted++;
					const bool shown = std::binary_search(kept.begin(), kept.end(), instanceId);
					const Vector3 center =
							instance.position +
							instance.rotation * (Vector3(run.sphere) * instance.scale);
					AABB tight;	 // the triangle itself: widened survivors only grow
					for (const Vector3& corner : {Vector3(-0.5f, 0.0f, 0.0f),
								 Vector3(0.5f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f)}) {
						tight.expand(
								instance.position + instance.rotation * (corner * instance.scale));
					}
					const bool hidden =
							vertexShaderHides(instance, draw, view.cameraPosition, *prototype);
					// Within rounding of a fade's end either answer draws nothing.
					const float distance = glm::length(instance.position - view.cameraPosition);
					const bool borderline = std::abs(distance - draw.bandFar) < 0.01f;
					if (hidden && !borderline) {
						const float density =
								foliage::densityAt(distance, prototype->getDensityStart(),
										prototype->getDensityEnd(), prototype->getDensityFloor());
						if (instance.rank > density + 1e-3f || distance > draw.bandFar) {
							EXPECT_FALSE(shown) << "instance " << instanceId;
						}
					}
					bool centerInside = true;
					for (const Vector4& plane : view.frustum.planes) {
						centerInside &= glm::dot(Vector3(plane), center) + plane.w >= 0.0f;
					}
					if (!hidden && centerInside && !borderline) {
						expected++;
						EXPECT_TRUE(shown) << "instance " << instanceId;
					}
				}
			}
			EXPECT_GT(expected, 100u);
			EXPECT_LT(kept.size(), submitted);	// the point of the exercise
		}
	}
}
