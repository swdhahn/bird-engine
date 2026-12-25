#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "renders/metal/MLContext.h"
#include "renders/metal/MLFoliageCuller.h"
// Metal first: Objective-C defines nil, a name the engine uses.
#include "foliage/FoliageCulling.h"
#include "foliage/FoliagePrototype.h"
#include "foliage/FoliageSystem.h"
#include "renders/generic/Material.h"
#include "renders/generic/MeshArrays.h"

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

/**
 * Waits for the GPU and returns the surviving ids in ascending order. Both
 * sub-meshes must be drawn for all of them.
 */
std::vector<uint32_t> readVisibleIds(metal::MLContext& context, metal::MLFoliageCuller& culler,
		const metal::FoliageCullOutput& output) {
	const metal::MLSlice visible = culler.visible(output);
	const metal::MLSlice commands = culler.command(output, 0);
	// The culler keeps visible instances where only the GPU can read them.
	const size_t bytes = visible.buffer.length - visible.offset;
	id<MTLBuffer> copy = [context.device() newBufferWithLength:bytes
													   options:MTLResourceStorageModeShared];
	id<MTLBlitCommandEncoder> blit = [context.commandBuffer() blitCommandEncoder];
	[blit copyFromBuffer:visible.buffer
			 sourceOffset:visible.offset
				 toBuffer:copy
		destinationOffset:0
					 size:bytes];
	[blit endEncoding];
	context.finish();

	std::array<IndirectDrawCommand, 2> drawn;
	std::memcpy(drawn.data(), commands.contents(), sizeof(drawn));
	EXPECT_EQ(drawn[0].instanceCount, drawn[1].instanceCount);
	const auto* instances = static_cast<const FoliageInstanceGpu*>(copy.contents);
	std::vector<uint32_t> ids;
	for (uint32_t i = 0; i < drawn[0].instanceCount; i++) ids.push_back(instances[i].id);
	std::sort(ids.begin(), ids.end());
	return ids;
}

}  // namespace

TEST(MLFoliageCulling, KeepsWhatTheInstancedPathShows) {
	if (!metal::MLContext::isAvailable()) GTEST_SKIP() << "no Apple GPU";
	if (!std::filesystem::exists("assets/shaders/foliage_cull.comp.bird")) {
		GTEST_SKIP() << "needs baked shaders";
	}
	metal::MLContext& context = metal::MLContext::current();
	{
		// A plain unit triangle has bounds, so spheres have a known size.
		auto prototype = FoliagePrototype::fromMeshes(
				{createMeshFromArrays({-0.5f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f},
						{0, 1, 2}, std::make_shared<Material>())});
		prototype->setDensityFalloff(20.0f, 70.0f, 0.35f);
		prototype->setMaxDrawDistance(90.0f);
		FoliageSystem system;
		const uint32_t prototypeId = system.addPrototype(prototype);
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
		system.insertInstances(prototypeId, instances);
		std::vector<FoliageInstanceGpu> records = system.gpuInstances(prototypeId);
		id<MTLBuffer> buffer =
				[context.device() newBufferWithBytes:records.data()
											  length:records.size() * sizeof(FoliageInstanceGpu)
											 options:MTLResourceStorageModeShared];

		metal::MLFoliageCuller culler;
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

			metal::FoliageCullRun run;
			run.instances = buffer;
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
			const metal::FoliageCullOutput output = culler.add(run);
			culler.dispatch();
			const std::vector<uint32_t> kept = readVisibleIds(context, culler, output);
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
