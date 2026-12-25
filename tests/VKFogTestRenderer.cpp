#include <cstring>
#include <glm/gtc/packing.hpp>

#include "FogTestRenderer.h"
#include "VKTestContext.h"
#include "renders/generic/Material.h"
#include "renders/generic/MeshArrays.h"
#include "renders/vulkan/VKIBLEnvironment.h"
#include "renders/vulkan/VKRenderTargets.h"
#include "renders/vulkan/passes/VKFogPass.h"
#include "renders/vulkan/passes/VKShadowPass.h"
#include "util/ResourceManager.h"

using namespace bird;

namespace {

class VKFogTestRenderer final : public FogTestRenderer {
   public:
	explicit VKFogTestRenderer(std::unique_ptr<VKTestContext> context)
		: m_context(std::move(context)),
		  m_quad(GRAPHICS_PIPELINE_VULKAN),
		  m_targets(m_context->get().device(), m_context->get().samplers(), kWidth, kHeight),
		  m_image(m_context->get().device(), imageDescription()),
		  m_shadows(m_context->get(), prepared(), shadowSettings(), m_skinning),
		  m_fog(m_context->get(), m_resources),
		  m_occluder(createMeshFromArrays({-1.0f, -1.0f, -0.99f, 1.0f, -1.0f, -0.99f, 1.0f, 1.0f,
												  -0.99f, -1.0f, 1.0f, -0.99f},
				  {0, 1, 2, 0, 2, 3}, std::make_shared<Material>())) {}

   protected:
	void drawFrame(const Frame& frame) override {
		vk::VKFrames& frames = m_context->get().frames();
		if (m_drawn) frames.end();
		m_drawn = true;
		vk::VKCommands& commands = frames.commands();
		vk::VKFrameMemory& memory = frames.memory();
		commands.bindBlock(
				UBO_BINDING_GLOBAL, memory.uniform(&frame.globals, sizeof(frame.globals)));
		m_shadows.execute(commands, frame.shadows, occluders(frame));
		commands.bindBlock(UBO_BINDING_LIGHTS,
				memory.uniform(&frame.lightsBlock, sizeof(frame.lightsBlock)));
		vk::VKIBLEnvironment::bindForSampling(commands, nullptr);
		m_fog.prepare(
				commands, frame.view.environment, frame.lights, frame.view.volumes, frame.fog);

		vk::VKRenderPass wall;
		wall.colors.resize(1);
		wall.colors[0].image = &m_image;
		wall.colors[0].clear = true;
		wall.colors[0].clearValue.color = {{1.0f, 1.0f, 1.0f, 1.0f}};
		wall.depth.image = &m_targets.depth();
		wall.depth.clear = true;
		wall.depth.clearValue.depthStencil = {frame.depth, 0};
		commands.beginRendering(wall);
		commands.endRendering();
		commands.transition({{&m_targets.albedoOcclusion(), vk::VKUse::Sampled},
				{&m_targets.normalRoughnessMetallic(), vk::VKUse::Sampled}});
		m_targets.bindGBuffer(commands);
		vk::VKRenderPass fog;
		fog.colors.resize(1);
		fog.colors[0].image = &m_image;
		fog.depth.image = &m_targets.depth();
		fog.depthReadOnly = true;
		commands.beginRendering(fog);
		m_fog.execute(commands);
		commands.endRendering();
	}

	std::vector<Vector4> readImage() override {
		vk::VKFrames& frames = m_context->get().frames();
		const std::unique_ptr<vk::VKStorage> memory =
				frames.commands().readBack(m_image, sizeof(uint64_t));
		m_context->get().device()->waitFor(frames.flush());
		memory->invalidate();
		std::vector<uint64_t> halves(kWidth * kHeight);
		std::memcpy(halves.data(), memory->mapped(), halves.size() * sizeof(uint64_t));
		std::vector<Vector4> pixels;
		for (const uint64_t pixel : halves) pixels.push_back(glm::unpackHalf4x16(pixel));
		return pixels;
	}

   private:
	/** The engine never copies its HDR image, so the test brings one it can. */
	static vk::VKImageDescription imageDescription() {
		vk::VKImageDescription description;
		description.format = VK_FORMAT_R16G16B16A16_SFLOAT;
		description.extent = {kWidth, kHeight, 1};
		description.usage =
				VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		return description;
	}
	ResourceManager& prepared() {
		m_resources.init();
		return m_resources;
	}

	/** For an occluded view, a square before everything else in each shadow map. */
	std::vector<std::vector<RenderItem>> occluders(const Frame& frame) const {
		std::vector<std::vector<RenderItem>> casters(frame.shadows.views.size());
		if (!frame.view.occluded) return casters;
		for (size_t i = 0; i < casters.size(); i++) {
			RenderItem item;
			item.mesh = m_occluder.get();
			// The mesh is in clip space, which is affine for directional lights.
			item.model = glm::inverse(frame.shadows.views[i].viewProjection);
			casters[i].push_back(item);
		}
		return casters;
	}

	std::unique_ptr<VKTestContext> m_context;
	QuadPipeline m_quad;
	ResourceManager m_resources;
	vk::VKRenderTargets m_targets;
	vk::VKImage m_image;
	vk::VKSkinningBlock m_skinning;
	vk::VKShadowPass m_shadows;
	vk::VKFogPass m_fog;
	std::shared_ptr<Mesh> m_occluder;
	bool m_drawn = false;
};

}  // namespace

std::unique_ptr<FogTestRenderer> createVKFogTestRenderer() {
	auto context = std::make_unique<VKTestContext>();
	if (!context->available()) throw RendererUnavailable("no Vulkan device: " + context->error());
	return std::make_unique<VKFogTestRenderer>(std::move(context));
}
