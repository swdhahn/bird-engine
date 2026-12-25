#include "MLPipeline.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

#include "../../Application.h"
#include "../../platform/Platform.h"
#include "../../scene/2D/UIManager.h"
#include "../../util/ResourceManager.h"
#include "../generic/Font.h"
#include "../generic/RenderScale.h"
#include "MLContext.h"
#include "MLFrameCapture.h"
#include "MLIBLEnvironment.h"

namespace bird::metal {

namespace {

/** Largest 2D texture of every Apple GPU since Apple3. */
constexpr uint32_t kMaxTextureSize = 16384;

}  // namespace

MLPipeline::MLPipeline() : GraphicsPipeline(GRAPHICS_PIPELINE_METAL) {}

MLPipeline::~MLPipeline() = default;

std::string MLPipeline::getName() const {
	return "Metal Pipeline";
}

void MLPipeline::init() {
	if (RESOURCE_MANAGER == nullptr) {
		throw std::logic_error("MLPipeline::init: construct the ResourceManager first.");
	}
	ResourceManager& resources = *RESOURCE_MANAGER;
	@autoreleasepool {
		m_pWindow = platform::createWindow(
				WINDOW_WIDTH, WINDOW_HEIGHT, "Bird Engine - Application");
		m_swapChain = std::make_unique<MLSwapChain>(m_pWindow->nativeWindow());
		initializeGraphicSpecifics();

		m_lightsBlock =
				BufferBuilder<LightsUBOData>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
						.data(std::make_unique<LightsUBOData[]>(1), 1)
						.bindingPoint(UBO_BINDING_LIGHTS)
						.build();
		m_skinning = std::make_unique<MLSkinningBlock>();
		ShadowSettings shadows{};
		if (const char* size = std::getenv("BIRD_EXP_ATLAS")) {
			shadows.directionalAtlasSize = std::atoi(size);
		}
		m_shadowPass = std::make_unique<MLShadowPass>(resources, shadows, *m_skinning);
		m_foliage = std::make_unique<MLFoliageRenderer>(resources);
		m_gBufferPass = std::make_unique<MLGBufferPass>(resources, *m_skinning);
		m_lightingPass = std::make_unique<MLLightingPass>(resources);
		m_skyboxPass = std::make_unique<MLSkyboxPass>(resources);
		m_fogPass = std::make_unique<MLFogPass>(resources);
		m_forwardPass = std::make_unique<MLForwardPass>(resources, *m_skinning);
		m_postProcessPass = std::make_unique<MLPostProcessPass>(resources);
		m_uiRenderer = std::make_unique<MLUIRenderer>(resources);
		m_debugRenderer = std::make_unique<MLDebugRenderer>(resources);
		updateRenderTargets();
	}
}

void MLPipeline::updateRenderTargets() {
	const WorldEnvironment& env = m_camera->getWorldEnvironment();
	const render_scale::TargetSize size =
			env.renderHeight > 0 ? render_scale::targetSizeForHeight(WINDOW_WIDTH, WINDOW_HEIGHT,
										   env.renderHeight, kMaxTextureSize)
								 : render_scale::targetSize(WINDOW_WIDTH, WINDOW_HEIGHT,
										   env.renderScale, kMaxTextureSize);
	if (m_targets &&
			size == render_scale::TargetSize{m_targets->width(), m_targets->height()}) {
		return;
	}
	m_targets.reset();	// frees the old memory before taking the new
	m_targets = std::make_unique<MLRenderTargets>(size.width, size.height);
}

void MLPipeline::renderRootScene(Scene* scene) {
	// Rendering draws every registered mesh once; the scene tree only
	// decides registration, so nested scenes are not traversed here.
	(void)scene;
	@autoreleasepool {
		frame_stats::beginFrame();
		renderWorld();
		renderWindow();
		publishFrameStats();
		m_frameIndex++;
	}
}

void MLPipeline::present() {
	// renderWindow() handed the image to the system with the frame's commands.
}

void MLPipeline::renderWorld() {
	m_skinning->beginFrame();  // palettes were rewritten since last frame
	updateRenderOrigin();
	updateRenderTargets();
	GlobalUBOData global = buildGlobalData();
	// Shaders divide gl_FragCoord by this, so it is the targets' size.
	const float width = static_cast<float>(m_targets->width());
	const float height = static_cast<float>(m_targets->height());
	global.screenSize = Vector4(width, height, 1.0f / width, 1.0f / height);
	m_globalUBO->update(&global, 1, 0);
	m_globalUBO->bindToBindingPoint();

	const Matrix4 viewProjection = global.perspective * global.view;
	const Frustum frustum = Frustum::fromViewProjection(viewProjection);
	buildRenderQueue(frustum);

	const WorldEnvironment& env = m_camera->getWorldEnvironment();
	std::vector<LightSnapshot> lights = snapshotLights();
	m_lastLightCount = static_cast<uint32_t>(lights.size());
	ShadowCameraInfo cameraInfo;
	cameraInfo.inverseView = global.inverseView;
	cameraInfo.position = Vector3(global.viewPos);
	cameraInfo.fovY = m_camera->getFieldOfView();
	cameraInfo.aspect = width / height;
	cameraInfo.nearPlane = m_camera->getNearPlane();
	cameraInfo.shadowDistance =
			std::isfinite(env.shadowDistance)
					? std::clamp(env.shadowDistance, 1.0f, m_camera->getFarPlane())
					: 120.0f;
	const ShadowPlan shadowPlan =
			planShadows(lights, cameraInfo, frustum, m_shadowPass->settings());
	gatherShadowCasters(shadowPlan);

	FoliageFrameInfo foliageFrame;
	foliageFrame.viewProjection = viewProjection;
	foliageFrame.cameraPosition = cameraInfo.position;
	foliageFrame.renderOrigin = m_renderOrigin;
	foliageFrame.projectionScale = global.perspective[1][1];
	foliageFrame.frustum = frustum;
	foliageFrame.deltaSeconds = m_shaderDelta;
	m_foliage->prepareFrame(m_foliageSystems, foliageFrame, shadowPlan.views, env,
			m_frustumCuller.mutableStats());

	frame_stats::setCategory(DrawCategory::Shadow);
	m_shadowPass->execute(shadowPlan, m_shadowCasters, [this](size_t view, MLRenderEncoder& encoder) {
		m_foliage->drawShadowView(view, encoder);
	});
	frame_stats::setCategory(DrawCategory::Scene);

	LightsUBOData lightBlock = buildLightsBlock(
			lights, selectForwardLights(lights, cameraInfo.position, frustum, MAX_FORWARD_LIGHTS));
	m_lightsBlock->update(&lightBlock, 1, 0);
	m_lightsBlock->bindToBindingPoint();
	m_shadowPass->bindForSampling();
	MLIBLEnvironment::bindForSampling(env.environmentMap.get());

	FogFrameInfo fogFrame;
	fogFrame.viewProjection = viewProjection;
	fogFrame.cameraPosition = cameraInfo.position;
	fogFrame.renderOrigin = m_renderOrigin;
	fogFrame.frustum = frustum;
	fogFrame.deltaSeconds = m_shaderDelta;
	fogFrame.camera = m_camera;
	m_fogPass->prepare(env, lights, snapshotFogVolumes(), fogFrame);

	m_gBufferPass->execute(m_renderQueue.bucket(RenderBucket::Deferred), *m_targets, env.clearColor,
			[this](MLRenderEncoder& encoder) { m_foliage->drawGBuffer(encoder); });
	m_targets->copyDepth();
	m_targets->bindGBuffer();
	{
		MLRenderEncoder hdr(
				MLPassBuilder()
						.color(m_targets->hdrColor().storage(), MTLLoadActionLoad)
						.depth(m_targets->hdrDepth().storage(), MTLLoadActionLoad,
								MTLStoreActionDontCare),
				"HDR");
		m_lightingPass->execute(lights, frustum, hdr);
		if (env.renderSkybox && env.environmentMap) m_skyboxPass->execute(*env.environmentMap, hdr);
		m_fogPass->execute(hdr);
		m_forwardPass->execute(
				m_renderQueue, m_visibleParticleEmitters, global.view, m_renderOrigin, hdr);
		m_debugRenderer->draw(m_debugDraw, hdr);
	}
	m_postProcessPass->toneMap(*m_targets);
}

void MLPipeline::renderWindow() {
	const bool capture = frame_capture::isRequested(m_frameIndex);
	id<CAMetalDrawable> drawable =
			capture ? nil : m_swapChain->acquire(WINDOW_WIDTH, WINDOW_HEIGHT);
	id<MTLTexture> image = capture ? frame_capture::createTarget(WINDOW_WIDTH, WINDOW_HEIGHT)
								   : drawable.texture;
	if (image != nil) {
		MLRenderEncoder encoder(MLPassBuilder().color(image, MTLLoadActionDontCare), "Window");
		m_postProcessPass->present(*m_targets, encoder);
		// The UI is drawn after post-processing so that FXAA and tone mapping
		// leave the interface untouched.
		frame_stats::setCategory(DrawCategory::Interface);
		renderUI(encoder);
		frame_stats::setCategory(DrawCategory::Scene);
	}
	if (capture) frame_capture::write(image);
	MLContext::current().endFrame(drawable);
}

void MLPipeline::renderUI(MLRenderEncoder& encoder) {
	UIManager* uiManager = APPLICATION->getUIManager();
	const UIDrawList& drawList = uiManager->getDrawList();
	if (drawList.indices().empty()) return;
	GlobalUBOData uiGlobals{};
	// The window shows row 0 at the top, unlike every other target.
	uiGlobals.perspective = glm::scale(Matrix4(1.0f), Vector3(1.0f, -1.0f, 1.0f)) * m_orthoMatrix;
	uiGlobals.view = Matrix4(1.0f);
	m_globalUBO->update(&uiGlobals, 1, 0);
	m_globalUBO->bindToBindingPoint();
	m_uiRenderer->draw(drawList, uiManager->getFont()->getAtlas().get(), encoder);
}

void MLPipeline::onFoliageSystemRemoved(FoliageSystem* foliage) {
	if (m_foliage) m_foliage->release(foliage);
}

void MLPipeline::cleanUp() {
	m_debugRenderer.reset();
	m_uiRenderer.reset();
	m_postProcessPass.reset();
	m_forwardPass.reset();
	m_fogPass.reset();
	m_skyboxPass.reset();
	m_lightingPass.reset();
	m_gBufferPass.reset();
	m_foliage.reset();
	m_shadowPass.reset();
	m_skinning.reset();	 // after the passes that reference it
	MLIBLEnvironment::releaseSharedResources();
	m_targets.reset();
	m_lightsBlock.reset();
	releaseGraphicSpecifics();
	m_swapChain.reset();
	m_pWindow.reset();
}

}  // namespace bird::metal
