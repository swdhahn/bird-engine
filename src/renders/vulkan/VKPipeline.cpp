#include "VKPipeline.h"

#include <stdexcept>

#include "../../Application.h"
#include "../../platform/Platform.h"
#include "../../scene/2D/UIManager.h"
#include "../../util/ResourceManager.h"
#include "../generic/FrameCapture.h"
#include "../generic/FrameStats.h"
#include "VKIBLEnvironment.h"
#include "VKShader.h"
#include "VKSurface.h"
#include "VKTexture.h"

namespace bird::vk {

VKPipeline::VKPipeline() : GraphicsPipeline(GRAPHICS_PIPELINE_VULKAN) {}

VKPipeline::~VKPipeline() {}

void VKPipeline::init() {
	m_pWindow = platform::createWindow(WINDOW_WIDTH, WINDOW_HEIGHT, "Bird Engine - Application");
	const NativeWindow window = m_pWindow->nativeWindow();
	auto instance = std::make_shared<VKInstance>();
	const VkSurfaceKHR surface = createSurface(instance->handle(), window);
	auto device = std::make_shared<VKDevice>(instance, surface);
	m_swapChain = std::make_unique<VKSwapChain>(device, surface, window);
	m_context = std::make_unique<VKContext>(device);

	initializeGraphicSpecifics();
	if (RESOURCE_MANAGER == nullptr) {
		throw std::logic_error("VKPipeline::init: construct the ResourceManager first.");
	}
	ResourceManager& resources = *RESOURCE_MANAGER;
	m_uiShader = resources.loadShader("assets/shaders/ui.vert", "assets/shaders/ui.frag");
	m_debugLineShader = resources.loadShader(
			"assets/shaders/debug_line.vert", "assets/shaders/debug_line.frag");
	m_debugRenderer = std::make_unique<VKDebugRenderer>();
	m_shadowPass =
			std::make_unique<VKShadowPass>(*m_context, resources, ShadowSettings{}, m_skinning);
	m_gBufferPass = std::make_unique<VKGBufferPass>(resources, m_skinning);
	m_lightingPass = std::make_unique<VKLightingPass>(resources);
	m_skyboxPass = std::make_unique<VKSkyboxPass>(resources);
	m_fogPass = std::make_unique<VKFogPass>(*m_context, resources);
	m_foliage = std::make_unique<VKFoliageRenderer>(*m_context, resources);
	m_forwardPass = std::make_unique<VKForwardPass>(*m_context, resources, m_skinning);
	m_postProcessPass = std::make_unique<VKPostProcessPass>(resources);
	updateRenderTargets();
}

void VKPipeline::updateRenderTargets() {
	const render_scale::TargetSize size =
			worldTargetSize(m_context->capabilities().maxTextureSize);
	if (m_targets && size == render_scale::TargetSize{m_targets->width(), m_targets->height()}) {
		return;
	}
	m_targets.reset();
	m_targets = std::make_unique<VKRenderTargets>(
			m_context->device(), m_context->samplers(), size.width, size.height);
}

void VKPipeline::renderRootScene(Scene* scene) {
	// Rendering draws every registered mesh once; the scene tree only
	// decides registration, so nested scenes are not traversed here.
	(void)scene;
	frame_stats::beginFrame();
	m_context->frames().setDrawing(true);
	renderWorld();
	renderWindow();
	m_context->frames().setDrawing(false);
	publishFrameStats();
}

void VKPipeline::renderWorld() {
	m_skinning.beginFrame();
	updateRenderTargets();
	const WorldFrame frame = prepareWorldFrame(
			m_targets->width(), m_targets->height(), m_shadowPass->settings());
	const WorldEnvironment& environment = m_camera->getWorldEnvironment();
	VKFrames& frames = m_context->frames();
	VKFrameMemory& memory = frames.memory();
	VKCommands& commands = frames.commands();
	commands.bindBlock(
			UBO_BINDING_GLOBAL, memory.uniform(&frame.globals, sizeof(frame.globals)));

	{
		const VKGpuScope scope(frames, "Foliage");
		m_foliage->prepareFrame(commands, m_foliageSystems, foliageFrameInfo(frame), environment,
				frame.shadows, m_frustumCuller.mutableStats());
	}
	{
		const VKGpuScope scope(frames, "Shadows");
		frame_stats::setCategory(DrawCategory::Shadow);
		m_shadowPass->execute(commands, frame.shadows, m_shadowCasters,
				[&](size_t view) { m_foliage->drawShadowView(commands, view); });
		frame_stats::setCategory(DrawCategory::Scene);
	}
	commands.bindBlock(UBO_BINDING_LIGHTS,
			memory.uniform(&frame.forwardLights, sizeof(frame.forwardLights)));
	VKIBLEnvironment::bindForSampling(commands, environment.environmentMap.get());
	{
		const VKGpuScope scope(frames, "Fog grid");
		m_fogPass->prepare(
				commands, environment, frame.lights, snapshotFogVolumes(), fogFrameInfo(frame));
	}
	{
		const VKGpuScope scope(frames, "G-buffer");
		m_gBufferPass->execute(commands, m_renderQueue.bucket(RenderBucket::Deferred), *m_targets,
				environment.clearColor, [&] { m_foliage->drawGBuffer(commands); });
		commands.transition({{&m_targets->albedoOcclusion(), VKUse::Sampled},
				{&m_targets->normalRoughnessMetallic(), VKUse::Sampled}});
		m_targets->bindGBuffer(commands);
	}
	{
		const VKGpuScope scope(frames, "HDR");
		renderHdr(commands, frame);
	}
	const VKGpuScope scope(frames, "Tone mapping");
	m_postProcessPass->tonemap(commands, *m_targets);
}

void VKPipeline::renderHdr(VKCommands& commands, const WorldFrame& frame) {
	const WorldEnvironment& environment = m_camera->getWorldEnvironment();
	commands.beginRendering(m_targets->hdrPass(false));
	m_lightingPass->execute(commands, frame.lights, frame.frustum);
	if (environment.renderSkybox && environment.environmentMap) {
		m_skyboxPass->execute(commands, *environment.environmentMap);
	}
	m_fogPass->execute(commands);
	if (!m_renderQueue.bucket(RenderBucket::ForwardOpaque).empty() || !m_debugDraw.empty()) {
		commands.endRendering();
		commands.beginRendering(m_targets->hdrPass(true));
	}
	m_forwardPass->execute(
			commands, m_renderQueue, m_visibleParticleEmitters, frame.globals.view, m_renderOrigin);
	renderDebugLines(commands);
	commands.endRendering();
}

void VKPipeline::onFoliageSystemRemoved(FoliageSystem* foliage) {
	if (m_foliage) m_foliage->release(foliage);
}

void VKPipeline::renderDebugLines(VKCommands& commands) {
	commands.bindProgram(static_cast<const VKShader&>(*m_debugLineShader));
	m_debugRenderer->draw(commands, m_context->frames().memory(), m_debugDraw);
}

void VKPipeline::renderWindow() {
	VKFrames& frames = m_context->frames();
	m_swapChain->resize(WINDOW_WIDTH, WINDOW_HEIGHT);
	m_windowImage = m_swapChain->acquire(frames.imageReady());
	if (!m_windowImage) return;
	// The GPU starts on the world without waiting for the window's image.
	frames.flush();
	VKCommands& commands = frames.commands();
	VKRenderPass pass;
	VKTarget target;
	target.image = m_windowImage;
	target.discard = true;
	pass.colors = {target};
	{
		const VKGpuScope scope(frames, "Window");
		commands.beginRendering(pass);
		commands.setFlippedViewport(m_windowImage->extent());
		m_postProcessPass->resolve(commands, *m_targets);
		renderUI(commands);
		commands.endRendering();
	}
	captureFrameIfRequested();
	frames.commands().transition(*m_windowImage, VKUse::Present);
}

void VKPipeline::captureFrameIfRequested() {
	if (!FrameCapture::isDue() || !m_swapChain->canCopy()) return;
	const VkExtent2D extent = m_windowImage->extent();
	const VKStorage pixels(m_context->device(),
			static_cast<VkDeviceSize>(extent.width) * extent.height * 4, 0, VKMemoryKind::Readback);
	VKCommands& commands = m_context->frames().commands();
	commands.transition(*m_windowImage, VKUse::CopySource);
	VkBufferImageCopy region{};
	region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	region.imageExtent = {extent.width, extent.height, 1};
	vkCmdCopyImageToBuffer(commands.handle(), m_windowImage->handle(),
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pixels.handle(), 1, &region);
	// The draws must wait for the image, as the presenting submission does.
	m_context->device()->waitFor(m_context->frames().flush({m_context->frames().imageReady()}));
	pixels.invalidate();
	FrameCapture::write(static_cast<const uint8_t*>(pixels.mapped()), extent.width, extent.height,
			FrameCapture::RowOrder::TopFirst,
			m_windowImage->format() == VK_FORMAT_B8G8R8A8_UNORM);
	m_imageAwaited = true;
}

void VKPipeline::renderUI(VKCommands& commands) {
	UIManager* uiManager = APPLICATION->getUIManager();
	const UIDrawList& drawList = uiManager->getDrawList();
	if (drawList.indices().empty()) return;
	frame_stats::setCategory(DrawCategory::Interface);
	GlobalUBOData globals{};
	globals.perspective = m_orthoMatrix;
	globals.view = Matrix4(1.0f);
	commands.bindProgram(static_cast<const VKShader&>(*m_uiShader));
	commands.bindBlock(
			UBO_BINDING_GLOBAL, m_context->frames().memory().uniform(&globals, sizeof(globals)));
	m_uiRenderer.draw(commands, m_context->frames().memory(), drawList,
			uiManager->getFont()->getAtlas().get());
	frame_stats::setCategory(DrawCategory::Scene);
}

void VKPipeline::present() {
	if (!m_windowImage) {
		m_context->frames().end();
		return;
	}
	VKSubmitSync sync;
	if (!m_imageAwaited) sync.wait = m_context->frames().imageReady();
	m_imageAwaited = false;
	sync.signal = m_swapChain->drawn();
	m_context->frames().end(sync);
	m_swapChain->present();
	m_windowImage = nullptr;
}

void VKPipeline::cleanUp() {
	m_context->frames().finish();
	m_debugRenderer.reset();
	m_postProcessPass.reset();
	m_forwardPass.reset();
	m_foliage.reset();
	m_fogPass.reset();
	m_skyboxPass.reset();
	m_lightingPass.reset();
	m_gBufferPass.reset();
	m_shadowPass.reset();
	m_targets.reset();
	VKIBLEnvironment::releaseSharedResources();
	m_debugLineShader.reset();
	m_uiShader.reset();
	releaseGraphicSpecifics();
	m_swapChain.reset();
	m_context.reset();
	m_pWindow.reset();
}

std::string VKPipeline::getName() const {
	return "Vulkan Pipeline";
}

}  // namespace bird::vk
