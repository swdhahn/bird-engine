#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "FogTestRenderer.h"
#include "FoliageCullingCheck.h"
#include "VKTestContext.h"
#include "renders/generic/Material.h"
#include "renders/generic/MeshArrays.h"
#include "renders/vulkan/VKFoliageCuller.h"
#include "renders/vulkan/VKIBLEnvironment.h"
#include "util/ResourceManager.h"

using namespace bird;

#define REQUIRE_VULKAN(context) \
	if (!context.available()) GTEST_SKIP() << "no Vulkan device: " << context.error()

TEST(VKFoliageCuller, KeepsWhatTheInstancedPathShows) {
	const VKTestContext context;
	REQUIRE_VULKAN(context);
	vk::VKContext& vulkan = context.get();
	vk::VKFoliageCuller culler(vulkan);
	checkFoliageCulling([&](const std::vector<FoliageInstanceGpu>& instances,
								const foliage::CullRun& run) {
		const VkDeviceSize bytes = instances.size() * sizeof(FoliageInstanceGpu);
		const vk::VKStorage storage(vulkan.device(), bytes,
				VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
				vk::VKMemoryKind::Device);
		vulkan.uploads().fillBuffer(storage, instances.data(), bytes);
		culler.beginFrame();
		const size_t index = culler.add(storage, run);
		culler.dispatch(vulkan.frames().commands());
		const std::vector<uint32_t> kept = culler.readVisibleIds(index);
		vulkan.frames().end();
		return kept;
	});
}

TEST(VKFrames, ReadsBackWhatWasDrawnOverManyFrames) {
	const VKTestContext context;
	REQUIRE_VULKAN(context);
	vk::VKContext& vulkan = context.get();
	vk::VKImageDescription description;
	description.extent = {5, 3, 1};
	description.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	vk::VKImage image(vulkan.device(), description);
	for (uint32_t frame = 0; frame < 3 * vk::VKFrames::kFramesInFlight; frame++) {
		vk::VKRenderPass pass;
		pass.colors.resize(1);
		pass.colors[0].image = &image;
		pass.colors[0].clear = true;
		pass.colors[0].clearValue.color = {{static_cast<float>(frame) / 255.0f, 0.0f, 0.0f, 1.0f}};
		vk::VKCommands& commands = vulkan.frames().commands();
		commands.beginRendering(pass);
		commands.endRendering();
		const std::unique_ptr<vk::VKStorage> pixels = commands.readBack(image, 4);
		vulkan.device()->waitFor(vulkan.frames().flush());
		pixels->invalidate();
		const auto* bytes = static_cast<const uint8_t*>(pixels->mapped());
		for (size_t i = 0; i < 15; i++) ASSERT_EQ(bytes[4 * i], frame);
		vulkan.frames().end();
	}
}

TEST(VKContext, ResourcesMayOutliveTheRenderer) {
	std::shared_ptr<Mesh> mesh;
	uint32_t messages = 0;
	{
		const VKTestContext context;
		REQUIRE_VULKAN(context);
		mesh = createMeshFromArrays({0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f},
				{0, 1, 2}, std::make_shared<Material>());
		messages = vk::VKInstance::validationMessageCount();
	}
	EXPECT_EQ(vk::VKContext::find(), nullptr);
	mesh.reset();  // destroys the device as well
	EXPECT_EQ(vk::VKInstance::validationMessageCount(), messages);
}

TEST(VKIBLEnvironment, LoadsWhileManyUploadsWait) {
	const VKTestContext context;
	REQUIRE_VULKAN(context);
	const QuadPipeline quad(GRAPHICS_PIPELINE_VULKAN);
	ResourceManager resources;
	resources.init();
	ResourceManager* const previous = RESOURCE_MANAGER;
	ResourceManager::setGlobal(&resources);
	vk::VKContext& vulkan = context.get();
	// The next copy submits the frame early, which must not happen amid a pass.
	const std::vector<uint8_t> bytes(128u << 20);
	const vk::VKStorage target(vulkan.device(), bytes.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
			vk::VKMemoryKind::Device);
	vulkan.uploads().updateBuffer(target, bytes.data(), bytes.size(), 0);
	EXPECT_NE(vk::VKIBLEnvironment::createProcedural({}, {}), nullptr);
	vk::VKIBLEnvironment::releaseSharedResources();
	ResourceManager::setGlobal(previous);
}

TEST(VKSwapChain, FollowsTheSizeOfTheWindow) {
	const VKTestContext context(VKTestContext::Output::Window);
	REQUIRE_VULKAN(context);
	vk::VKContext& vulkan = context.get();
	vk::VKSwapChain& chain = context.swapChain();
	const auto showFrame = [&]() -> VkExtent2D {
		vk::VKFrames& frames = vulkan.frames();
		vk::VKImage* image = chain.acquire(frames.imageReady());
		if (image == nullptr) {
			frames.end();
			return {0, 0};
		}
		vk::VKRenderPass pass;
		pass.colors.resize(1);
		pass.colors[0].image = image;
		pass.colors[0].clear = true;
		frames.commands().beginRendering(pass);
		frames.commands().endRendering();
		frames.commands().transition(*image, vk::VKUse::Present);
		frames.end({frames.imageReady(), chain.drawn()});
		chain.present();
		return image->extent();
	};
	for (const uint32_t size : {64u, 128u, 0u, 96u, 64u}) {
		chain.resize(size, size);
		for (int frame = 0; frame < 4; frame++) {
			const VkExtent2D extent = showFrame();
			EXPECT_EQ(extent.width > 0, size > 0);
#if defined(__APPLE__)
			// Elsewhere the window itself decides.
			EXPECT_EQ(extent.width, size);
			EXPECT_EQ(extent.height, size);
#endif
		}
	}
}
