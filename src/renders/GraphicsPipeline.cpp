//
// Created by Seth Hahn on 11/6/22.
//

#include "GraphicsPipeline.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <stdexcept>

#include "../animation/skeletal/PoseOps.h"
#include "../animation/skeletal/SkeletalAnimationComponent.h"
#include "../diagnostics/Profiler.h"
#include "../foliage/FoliageFrame.h"
#include "../scene/components/FogVolumeComponent.h"
#include "../world/TerrainHorizonMap.h"
#include "generic/Material.h"
#include "generic/Mesh.h"
#include "generic/RawBuffer.h"
#include "generic/RenderOrigin.h"

namespace bird {

GraphicsPipelineType CURRENT_GRAPHICS_PIPELINE = GRAPHICS_PIPELINE_NONE;

GraphicsPipelineType currentGraphicsPipeline() {
	return CURRENT_GRAPHICS_PIPELINE;
}

void setCurrentGraphicsPipeline(GraphicsPipelineType pipeline) {
	CURRENT_GRAPHICS_PIPELINE = pipeline;
}

GraphicsPipelineType graphicsPipelineFromName(const std::string& name) {
	for (const GraphicsPipelineType pipeline :
			{GRAPHICS_PIPELINE_OPENGL, GRAPHICS_PIPELINE_VULKAN, GRAPHICS_PIPELINE_METAL}) {
		if (name == graphicsPipelineName(pipeline)) return pipeline;
	}
	throw std::invalid_argument("unknown renderer '" + name + "'");
}

const char* graphicsPipelineName(GraphicsPipelineType pipeline) {
	switch (pipeline) {
		case GRAPHICS_PIPELINE_OPENGL:
			return "opengl";
		case GRAPHICS_PIPELINE_VULKAN:
			return "vulkan";
		case GRAPHICS_PIPELINE_METAL:
			return "metal";
		default:
			return "none";
	}
}

std::shared_ptr<Mesh> GraphicsPipeline::s_quad_mesh = nullptr;

uint32_t WINDOW_WIDTH = 1280;
uint32_t WINDOW_HEIGHT = 720;

GraphicsPipeline::GraphicsPipeline(GraphicsPipelineType graphicsPipeline) {
	CURRENT_GRAPHICS_PIPELINE = graphicsPipeline;
	m_defaultCamera = new DefaultCamera(
		WINDOW_WIDTH, WINDOW_HEIGHT);  // TODO: Make this configurable
	m_camera = m_defaultCamera;
	m_orthoMatrix = glm::ortho(0.0f, (float)WINDOW_WIDTH, (float)WINDOW_HEIGHT,
							   0.0f, -1.0f, 1.0f);
}

GraphicsPipeline::~GraphicsPipeline() {
	// So the default camera's destructor finds nothing to hand over.
	m_camera = nullptr;
	delete m_defaultCamera;
}

void GraphicsPipeline::initializeGraphicSpecifics() {
	std::unique_ptr<GlobalUBOData[]> globalUBOData =
		std::make_unique<GlobalUBOData[]>(1);
	m_globalUBO = BufferBuilder<GlobalUBOData>(BUFFER_UNIFORM | BUFFER_STAGED)
					  .data(std::move(globalUBOData), 1)
					  .bindingPoint(UBO_BINDING_GLOBAL)
					  .build();

	const float vertices[] = {
		-1.0f, 1.0f,  0.0f,	 // 0: Top-Left
		-1.0f, -1.0f, 0.0f,	 // 1: Bottom-Left
		1.0f,  1.0f,  0.0f,	 // 2: Top-Right
		1.0f,  -1.0f, 0.0f	 // 3: Bottom-Right
	};

	const float texCoords[] = {
		0.0f, 1.0f,	 // 0: Top-Left
		0.0f, 0.0f,	 // 1: Bottom-Left
		1.0f, 1.0f,	 // 2: Top-Right
		1.0f, 0.0f	 // 3: Bottom-Right
	};

	const unsigned int indices[] = {
		0, 1, 2,  // Triangle 1
		2, 1, 3	  // Triangle 2
	};

	std::unique_ptr<float[]> vert =
		std::make_unique<float[]>(sizeof(float) * 3 * 4);
	memcpy(vert.get(), vertices, sizeof(float) * 3 * 4);
	std::unique_ptr<float[]> tex =
		std::make_unique<float[]>(sizeof(float) * 2 * 4);
	memcpy(tex.get(), texCoords, sizeof(float) * 2 * 4);
	std::unique_ptr<uint32_t[]> ind =
		std::make_unique<uint32_t[]>(sizeof(uint32_t) * 6);
	memcpy(ind.get(), indices, sizeof(uint32_t) * 6);

	std::unique_ptr<bird::Buffer<float>> vertexBuffer =
		BufferBuilder<float>(bird::BUFFER_STAGED | bird::BUFFER_ARRAY)
			.data(std::move(vert), 3 * 4)
			.build();
	std::unique_ptr<bird::Buffer<float, 2>> texCoordBuffer =
		BufferBuilder<float, 2>(bird::BUFFER_STAGED | bird::BUFFER_ARRAY)
			.data(std::move(tex), 2 * 4)
			.build();
	std::unique_ptr<bird::Buffer<uint32_t>> indicesBuffer =
		BufferBuilder<uint32_t>(bird::BUFFER_STAGED |
								bird::BUFFER_ELEMENT_ARRAY)
			.data(std::move(ind), 6)
			.build();
	s_quad_mesh = MeshBuilder()
					  .setIndexBuffer(std::move(indicesBuffer))
					  .setVertexBuffer(std::move(vertexBuffer))
					  .setTextureCoordBuffer(std::move(texCoordBuffer))
					  .build();
}

void GraphicsPipeline::releaseGraphicSpecifics() {
	s_quad_mesh.reset();
	m_globalUBO.reset();
}

void GraphicsPipeline::present() {
	m_pWindow->present();
}

std::unique_ptr<Window>& GraphicsPipeline::getWindow() {
	return m_pWindow;
}

void GraphicsPipeline::setCamera(Camera* camera) {
	// Null selects the default camera, so there is always one to render with.
	m_camera = camera != nullptr ? camera : m_defaultCamera;
	// A camera built before a resize must adopt the current aspect ratio.
	m_camera->setViewportSize(WINDOW_WIDTH, WINDOW_HEIGHT);
}

void GraphicsPipeline::resize(uint32_t framebufferWidth,
							  uint32_t framebufferHeight, uint32_t uiWidth,
							  uint32_t uiHeight) {
	WINDOW_WIDTH = framebufferWidth;
	WINDOW_HEIGHT = framebufferHeight;
	m_orthoMatrix = glm::ortho(0.0f, static_cast<float>(uiWidth),
							   static_cast<float>(uiHeight), 0.0f, -1.0f, 1.0f);
	m_defaultCamera->setViewportSize(framebufferWidth, framebufferHeight);
	m_camera->setViewportSize(framebufferWidth, framebufferHeight);
}

Camera* GraphicsPipeline::getCamera() {
	return m_camera;
}

namespace {

using MeshSlot = uint32_t MeshRegistryEntry::*;

/** Adds a mesh to a list that stores each member's position in it. O(1). */
void listAdd(std::vector<MeshComponent*>& list, MeshComponent* mesh, MeshSlot slot) {
	uint32_t& index = mesh->_registryEntry().*slot;
	if (index != MeshRegistryEntry::kAbsent) return;
	index = static_cast<uint32_t>(list.size());
	list.push_back(mesh);
}

/** Removes a mesh by moving the last member into its place. O(1). */
void listRemove(std::vector<MeshComponent*>& list, MeshComponent* mesh, MeshSlot slot) {
	uint32_t& index = mesh->_registryEntry().*slot;
	if (index == MeshRegistryEntry::kAbsent) return;
	list[index] = list.back();
	list[index]->_registryEntry().*slot = index;
	list.pop_back();
	index = MeshRegistryEntry::kAbsent;
}

}  // namespace

void GraphicsPipeline::addMesh(MeshComponent* mesh) {
	if (mesh->_registryEntry().registered != MeshRegistryEntry::kAbsent) return;
	mesh->_spatialProxy() = MeshSpatialProxy{};
	listAdd(m_meshes, mesh, &MeshRegistryEntry::registered);
	listAdd(m_pendingSpatial, mesh, &MeshRegistryEntry::pending);
}

void GraphicsPipeline::removeMesh(MeshComponent* mesh) {
	_detachSpatialProxy(mesh);
	listRemove(m_meshes, mesh, &MeshRegistryEntry::registered);
	listRemove(m_dynamicMeshes, mesh, &MeshRegistryEntry::dynamic);
	listRemove(m_pendingSpatial, mesh, &MeshRegistryEntry::pending);
}

void GraphicsPipeline::_refreshMesh(MeshComponent* mesh) {
	if (mesh->_registryEntry().registered == MeshRegistryEntry::kAbsent) return;
	listAdd(m_pendingSpatial, mesh, &MeshRegistryEntry::pending);
}

void GraphicsPipeline::_detachSpatialProxy(MeshComponent* mesh) {
	MeshSpatialProxy& proxy = mesh->_spatialProxy();
	if (proxy.partition != nullptr) {
		proxy.partition->remove(proxy.id);
		for (auto it = m_partitionUse.begin(); it != m_partitionUse.end(); ++it) {
			if (it->first != proxy.partition) continue;
			if (--it->second == 0) m_partitionUse.erase(it);
			break;
		}
	}
	listRemove(m_unpartitionedMeshes, mesh, &MeshRegistryEntry::unpartitioned);
	proxy = MeshSpatialProxy{};
}

void GraphicsPipeline::_requeueSpatialProxy(MeshComponent* mesh) {
	_detachSpatialProxy(mesh);
	_refreshMesh(mesh);
}

void GraphicsPipeline::addLight(LightComponent* light) {
	if (std::find(m_lights.begin(), m_lights.end(), light) == m_lights.end()) {
		m_lights.push_back(light);
	}
}

void GraphicsPipeline::removeLight(LightComponent* light) {
	m_lights.erase(std::remove(m_lights.begin(), m_lights.end(), light),
				   m_lights.end());
}

void GraphicsPipeline::addParticleEmitter(ParticleEmitter* emitter) {
	if (std::find(m_particleEmitters.begin(), m_particleEmitters.end(),
				  emitter) == m_particleEmitters.end()) {
		m_particleEmitters.push_back(emitter);
	}
}

void GraphicsPipeline::addFoliageSystem(FoliageSystem* foliage) {
	if (std::find(m_foliageSystems.begin(), m_foliageSystems.end(), foliage) ==
		m_foliageSystems.end()) {
		m_foliageSystems.push_back(foliage);
	}
}

void GraphicsPipeline::removeFoliageSystem(FoliageSystem* foliage) {
	auto found = std::find(m_foliageSystems.begin(), m_foliageSystems.end(), foliage);
	if (found == m_foliageSystems.end()) return;
	m_foliageSystems.erase(found);
	onFoliageSystemRemoved(foliage);
}

void GraphicsPipeline::removeParticleEmitter(ParticleEmitter* emitter) {
	m_particleEmitters.erase(
		std::remove(m_particleEmitters.begin(), m_particleEmitters.end(),
					emitter),
		m_particleEmitters.end());
}

void GraphicsPipeline::addFogVolume(FogVolumeComponent* volume) {
	m_fogVolumes.push_back(volume);
}

void GraphicsPipeline::removeFogVolume(FogVolumeComponent* volume) {
	m_fogVolumes.erase(
			std::remove(m_fogVolumes.begin(), m_fogVolumes.end(), volume), m_fogVolumes.end());
}

std::vector<fog::VolumeSnapshot> GraphicsPipeline::snapshotFogVolumes() {
	std::vector<fog::VolumeSnapshot> snapshots;
	snapshots.reserve(m_fogVolumes.size());
	for (FogVolumeComponent* volume : m_fogVolumes) {
		WorldObject* object = volume->world_object();
		if (object == nullptr || !object->isVisibleInHierarchy()) continue;
		fog::VolumeSnapshot snapshot;
		snapshot.position = Vector3(object->getWorldPosition() - m_renderOrigin);
		snapshot.rotation = object->getWorldRotation();
		snapshot.halfSize = 0.5f * volume->getSize();
		snapshot.color = volume->getColor();
		snapshot.density = volume->getDensity();
		snapshot.edgeSoftness = volume->getEdgeSoftness();
		snapshot.heightFalloff = volume->getHeightFalloff();
		snapshot.sphere = volume->getShape() == FogVolumeShape::Sphere;
		snapshots.push_back(snapshot);
	}
	return snapshots;
}

void GraphicsPipeline::updateRenderOrigin() {
	m_renderOrigin = renderOriginFor(m_renderOrigin, m_camera->getEyePosition());
	m_debugDraw.setOrigin(m_renderOrigin);
}

GlobalUBOData GraphicsPipeline::buildGlobalData() const {
	const WorldEnvironment& env = m_camera->getWorldEnvironment();
	GlobalUBOData global{};
	global.perspective = m_camera->getPerspectiveMatrix();
	global.view = m_camera->getViewMatrix(m_renderOrigin);
	global.viewPos = Vector4(Vector3(m_camera->getEyePosition() - m_renderOrigin), 1.0f);
	global.inverseProjection = glm::inverse(global.perspective);
	global.inverseView = glm::inverse(global.view);
	const float width = static_cast<float>(WINDOW_WIDTH);
	const float height = static_cast<float>(WINDOW_HEIGHT);
	global.screenSize = Vector4(width, height, 1.0f / width, 1.0f / height);
	global.ambientAndExposure =
		Vector4(env.ambientColor * env.ambientIntensity, env.exposure);
	const float iblIntensity =
		env.environmentMap ? std::max(env.iblIntensity, 0.0f) : 0.0f;
	global.cameraParams =
		Vector4(m_camera->getNearPlane(), m_camera->getFarPlane(),
				static_cast<float>(env.debugView), iblIntensity);
	// Wrapping keeps float precision for sin/cos-driven effects; an hour
	// is far longer than any authored cycle.
	global.timeParams =
		Vector4(static_cast<float>(getShaderTime()),
				m_shaderDelta,
				static_cast<float>(m_shaderFrame % (1u << 24)), 0.0f);
	global.renderOrigin = Vector4(wrappedRenderOrigin(m_renderOrigin), 0.0f);
	return global;
}

namespace {

/** The mesh's host's skeletal animation, or null. O(1) until components change. */
SkeletalAnimationComponent* findSkeletalAnimation(MeshComponent* mesh) {
	MeshRegistryEntry& entry = mesh->_registryEntry();
	WorldObject* object = mesh->world_object();
	if (entry.skeletalRevision == object->getComponentRevision()) return entry.skeletal;
	entry.skeletalRevision = object->getComponentRevision();
	entry.skeletal = nullptr;
	for (auto& component : object->getComponents()) {
		entry.skeletal = dynamic_cast<SkeletalAnimationComponent*>(component.get());
		if (entry.skeletal != nullptr) break;
	}
	return entry.skeletal;
}

}  // namespace

namespace {

/** The scene whose partition a mesh's object indexes into, or null. */
Scene* owningScene(WorldObject* object) {
	if (object == nullptr) return nullptr;
	if (auto* scene = dynamic_cast<Scene*>(object)) return scene;
	return object->getParent();
}

/** Sum of the meshes' bounds revisions plus their count. */
uint64_t boundsSignature(MeshComponent* component) {
	uint64_t signature = static_cast<uint64_t>(component->getMeshCount());
	for (const auto& mesh : component->getMeshes()) {
		if (mesh) signature += mesh->getBoundsRevision();
	}
	return signature;
}

/**
 * Builds the draw for one sub-mesh: model, skin palette and bounds, relative
 * to the render origin.
 * @return False when the sub-mesh has no material.
 */
bool makeRenderItem(MeshComponent* component, int index, SkeletalAnimationComponent* skeletal,
		const WorldVector3& origin, RenderItem& item) {
	Material* material = component->getMaterial(index).get();
	if (material == nullptr) return false;
	item = RenderItem{};
	item.mesh = component->getMeshes()[index].get();
	item.material = material;
	item.model = component->world_object()->getRenderMatrix(origin);
	AABB localBounds = item.mesh->getLocalBounds();
	if (skeletal && item.mesh->isSkinned()) {
		item.skinPalette = &skeletal->getSkinningPalette();
		const AABB posed = skinnedBounds(skeletal->getAnimator().getModelMatrices(),
										 item.mesh->getJointRadii());
		if (!posed.isEmpty()) localBounds = posed;
	}
	item.worldBounds = localBounds.transformed(item.model);
	return true;
}

/** World bounds of every sub-mesh of a component (posed when skinned). */
WorldAABB componentWorldBounds(MeshComponent* component, SkeletalAnimationComponent* skeletal) {
	const WorldVector3& origin = component->world_object()->getTransformPosition();
	const Matrix4 model = component->world_object()->getRenderMatrix(origin);
	AABB bounds;
	const int count = component->getMeshCount();
	for (int i = 0; i < count; i++) {
		if (!component->getMeshes()[i]) continue;
		AABB local = component->getMeshes()[i]->getLocalBounds();
		if (skeletal && component->getMeshes()[i]->isSkinned()) {
			const AABB posed = skinnedBounds(skeletal->getAnimator().getModelMatrices(),
											 component->getMeshes()[i]->getJointRadii());
			if (!posed.isEmpty()) local = posed;
		}
		bounds.expand(local.transformed(model));
	}
	return WorldAABB(bounds, origin);
}

}  // namespace

void GraphicsPipeline::refreshSpatialProxies() {
	PROFILE_SCOPE("SpatialRefresh");
	m_refreshScratch.swap(m_pendingSpatial);
	for (MeshComponent* component : m_refreshScratch) {
		component->_registryEntry().pending = MeshRegistryEntry::kAbsent;
		WorldObject* object = component->world_object();
		if (object == nullptr) continue;
		if (object->isStatic() && findSkeletalAnimation(component) == nullptr) {
			listRemove(m_dynamicMeshes, component, &MeshRegistryEntry::dynamic);
			// Moved after this frame's matrix update: look again next frame.
			if (object->needsMatrixUpdate()) _refreshMesh(component);
		} else {
			listAdd(m_dynamicMeshes, component, &MeshRegistryEntry::dynamic);
		}
		refreshSpatialProxy(component, true);
	}
	m_refreshScratch.clear();
	if (Mesh::boundsEpoch() != m_seenBoundsEpoch) {
		m_seenBoundsEpoch = Mesh::boundsEpoch();
		for (MeshComponent* component : m_meshes) refreshSpatialProxy(component, false);
		return;
	}
	for (MeshComponent* component : m_dynamicMeshes) refreshSpatialProxy(component, false);
}

void GraphicsPipeline::refreshSpatialProxy(MeshComponent* component, bool force) {
	WorldObject* object = component->world_object();
	if (object == nullptr) return;
	MeshSpatialProxy& proxy = component->_spatialProxy();
	SkeletalAnimationComponent* skeletal = findSkeletalAnimation(component);
	const uint64_t signature = boundsSignature(component);
	const bool placed = proxy.partition != nullptr ||
						component->_registryEntry().unpartitioned != MeshRegistryEntry::kAbsent;
	if (!force && placed && skeletal == nullptr &&
			proxy.transformRevision == object->getTransformRevision() &&
			proxy.boundsSignature == signature) {
		return;
	}
	const WorldAABB bounds = componentWorldBounds(component, skeletal);
	if (!placed) {
		Scene* scene = owningScene(object);
		SpatialPartition* partition = scene ? scene->getSpatialPartition() : nullptr;
		if (partition == nullptr) {
			listAdd(m_unpartitionedMeshes, component, &MeshRegistryEntry::unpartitioned);
		} else {
			proxy.id = partition->insert(bounds, component,
					static_cast<uint32_t>(std::max(component->getMeshCount(), 0)));
			proxy.partition = partition;
			auto use = std::find_if(m_partitionUse.begin(), m_partitionUse.end(),
					[partition](const auto& entry) { return entry.first == partition; });
			if (use == m_partitionUse.end()) {
				m_partitionUse.emplace_back(partition, 1u);
			} else {
				use->second++;
			}
		}
	} else if (proxy.partition != nullptr) {
		proxy.partition->update(proxy.id, bounds);
	}
	// A stale matrix (moved after this frame's update) forces a recheck.
	proxy.transformRevision = object->needsMatrixUpdate() ? ~0ull : object->getTransformRevision();
	proxy.boundsSignature = signature;
}

SpatialQueryStats GraphicsPipeline::queryMeshes(const Frustum& frustum,
												std::vector<MeshComponent*>& out) {
	SpatialQueryStats total;
	if (!m_frustumCuller.isEnabled()) {
		out.insert(out.end(), m_meshes.begin(), m_meshes.end());
		return total;
	}
	for (const auto& [partition, count] : m_partitionUse) {
		m_queryScratch.clear();
		const SpatialQueryStats stats =
				partition->queryFrustum(frustum, m_renderOrigin, m_queryScratch);
		for (void* payload : m_queryScratch) out.push_back(static_cast<MeshComponent*>(payload));
		total.cellsTested += stats.cellsTested;
		total.cellsRejected += stats.cellsRejected;
		total.proxiesTested += stats.proxiesTested;
		total.proxiesReturned += stats.proxiesReturned;
		total.weightRejected += stats.weightRejected;
	}
	out.insert(out.end(), m_unpartitionedMeshes.begin(), m_unpartitionedMeshes.end());
	return total;
}

render_scale::TargetSize GraphicsPipeline::worldTargetSize(uint32_t maxSize) const {
	const WorldEnvironment& environment = m_camera->getWorldEnvironment();
	return environment.renderHeight > 0
				   ? render_scale::targetSizeForHeight(
							 WINDOW_WIDTH, WINDOW_HEIGHT, environment.renderHeight, maxSize)
				   : render_scale::targetSize(
							 WINDOW_WIDTH, WINDOW_HEIGHT, environment.renderScale, maxSize);
}

WorldFrame GraphicsPipeline::prepareWorldFrame(
		uint32_t targetWidth, uint32_t targetHeight, const ShadowSettings& shadowSettings) {
	updateRenderOrigin();
	WorldFrame frame;
	frame.targetWidth = targetWidth;
	frame.targetHeight = targetHeight;
	frame.globals = buildGlobalData();
	// Shaders divide gl_FragCoord by this, so it is the targets' size.
	const float width = static_cast<float>(targetWidth);
	const float height = static_cast<float>(targetHeight);
	frame.globals.screenSize = Vector4(width, height, 1.0f / width, 1.0f / height);
	frame.viewProjection = frame.globals.perspective * frame.globals.view;
	frame.cameraPosition = Vector3(frame.globals.viewPos);
	frame.frustum = Frustum::fromViewProjection(frame.viewProjection);
	buildRenderQueue(frame.frustum);

	frame.lights = snapshotLights();
	m_lastLightCount = static_cast<uint32_t>(frame.lights.size());
	ShadowCameraInfo camera;
	camera.inverseView = frame.globals.inverseView;
	camera.position = frame.cameraPosition;
	camera.fovY = m_camera->getFieldOfView();
	camera.aspect = width / height;
	camera.nearPlane = m_camera->getNearPlane();
	const float distance = m_camera->getWorldEnvironment().shadowDistance;
	camera.shadowDistance =
			std::isfinite(distance) ? std::clamp(distance, 1.0f, m_camera->getFarPlane()) : 120.0f;
	frame.shadows = planShadows(frame.lights, camera, frame.frustum, shadowSettings);
	gatherShadowCasters(frame.shadows);
	frame.forwardLights = buildLightsBlock(
			frame.lights, selectForwardLights(frame.lights, frame.cameraPosition, frame.frustum,
								  MAX_FORWARD_LIGHTS));
	return frame;
}

bool GraphicsPipeline::applyTerrainHorizons(ShadowPlan& plan) const {
	const WorldEnvironment& environment = m_camera->getWorldEnvironment();
	if (m_terrainHorizons == nullptr ||
		(!environment.terrainShadows && environment.terrainOcclusion <= 0.0f)) {
		return false;
	}
	// w carries both settings: the occlusion, or -1 - occlusion when the hills
	// hide no sun (see ShadowUBOData::terrainHorizon).
	Vector4 placement = m_terrainHorizons->placement();
	const float occlusion = std::clamp(environment.terrainOcclusion, 0.0f, 1.0f);
	placement.w = environment.terrainShadows ? occlusion : -1.0f - occlusion;
	plan.gpuData.terrainHorizon = placement;
	return true;
}

FogFrameInfo GraphicsPipeline::fogFrameInfo(const WorldFrame& frame) const {
	FogFrameInfo info;
	info.viewProjection = frame.viewProjection;
	info.cameraPosition = frame.cameraPosition;
	info.renderOrigin = m_renderOrigin;
	info.frustum = frame.frustum;
	info.deltaSeconds = m_shaderDelta;
	info.camera = m_camera;
	return info;
}

FoliageFrameInfo GraphicsPipeline::foliageFrameInfo(const WorldFrame& frame) const {
	FoliageFrameInfo info;
	info.viewProjection = frame.viewProjection;
	info.cameraPosition = frame.cameraPosition;
	info.renderOrigin = m_renderOrigin;
	info.projectionScale = frame.globals.perspective[1][1];
	info.frustum = frame.frustum;
	info.deltaSeconds = m_shaderDelta;
	info.targetWidth = frame.targetWidth;
	info.targetHeight = frame.targetHeight;
	return info;
}

void GraphicsPipeline::buildRenderQueue(const Frustum& frustum) {
	PROFILE_SCOPE("RenderQueue");
	m_renderQueue.clear();
	m_hiddenMeshes = 0;
	m_visibleParticleEmitters.clear();
	m_frustumCuller.beginFrame(frustum);
	refreshSpatialProxies();

	m_visibleScratch.clear();
	const SpatialQueryStats query = queryMeshes(frustum, m_visibleScratch);
	m_frustumCuller.recordPartitionQuery(query.weightRejected, query.cellsTested,
										 query.cellsRejected);

	const Matrix4 view = m_camera->getViewMatrix(m_renderOrigin);
	for (MeshComponent* component : m_visibleScratch) {
		WorldObject* object = component->world_object();
		if (!object->isVisibleInHierarchy()) {
			m_hiddenMeshes += static_cast<uint32_t>(component->getMeshCount());
			continue;
		}
		// Skinned meshes without an animation component draw in bind pose.
		SkeletalAnimationComponent* skeletal = findSkeletalAnimation(component);
		const int meshCount = component->getMeshCount();
		for (int i = 0; i < meshCount; i++) {
			RenderItem item;
			if (!makeRenderItem(component, i, skeletal, m_renderOrigin, item)) continue;
			const RenderBucket bucket = classifyMaterial(*item.material);
			if (!m_frustumCuller.testMesh(item.worldBounds, bucket)) continue;
			item.viewDepth = -(view * Vector4(item.worldBounds.center(), 1.0f)).z;
			m_renderQueue.submit(item);
		}
	}
	m_renderQueue.sort();

	for (ParticleEmitter* emitter : m_particleEmitters) {
		if (emitter == nullptr || emitter->getActiveCount() == 0) continue;
		// Hidden emitters keep simulating; they are only not drawn.
		if (emitter->world_object() &&
			!emitter->world_object()->isVisibleInHierarchy()) {
			continue;
		}
		if (!m_frustumCuller.testParticleEmitter(
					emitter->getWorldBounds().relativeTo(m_renderOrigin))) {
			continue;
		}
		m_visibleParticleEmitters.push_back(emitter);
	}
}

void GraphicsPipeline::gatherShadowCasters(const ShadowPlan& plan) {
	PROFILE_SCOPE("ShadowGather");
	m_shadowCasters.resize(plan.views.size());
	for (auto& casters : m_shadowCasters) casters.clear();
	for (size_t v = 0; v < plan.views.size(); v++) {
		const ShadowView& view = plan.views[v];
		m_visibleScratch.clear();
		queryMeshes(view.frustum, m_visibleScratch);
		for (MeshComponent* component : m_visibleScratch) {
			WorldObject* object = component->world_object();
			if (!object->isVisibleInHierarchy()) continue;
			SkeletalAnimationComponent* skeletal = findSkeletalAnimation(component);
			const int meshCount = component->getMeshCount();
			for (int i = 0; i < meshCount; i++) {
				RenderItem item;
				if (!makeRenderItem(component, i, skeletal, m_renderOrigin, item)) continue;
				if (!item.material->castsShadows()) continue;
				if (!view.frustum.intersects(item.worldBounds)) continue;
				m_shadowCasters[v].push_back(item);
			}
		}
	}
}

std::vector<LightSnapshot> GraphicsPipeline::snapshotLights() {
	std::vector<LightSnapshot> snapshots;
	snapshots.reserve(m_lights.size());
	for (LightComponent* light : m_lights) {
		if (light->world_object() &&
			!light->world_object()->isVisibleInHierarchy()) {
			continue;
		}
		snapshots.push_back(snapshotLight(*light, m_renderOrigin));
	}
	return snapshots;
}

double GraphicsPipeline::getShaderTime() const { return std::fmod(m_shaderTime, 3600.0); }

void GraphicsPipeline::setFrameTime(double seconds, float delta) {
	m_shaderTime = seconds;
	m_shaderDelta = delta;
	++m_shaderFrame;
}

void GraphicsPipeline::publishFrameStats() {
	FrameStats stats = frame_stats::current();
	const CullingStats& culling = m_frustumCuller.getStats();
	stats.visibleMeshes = culling.rendered;
	stats.culledMeshes = culling.culled;
	stats.hiddenMeshes = m_hiddenMeshes;
	uint32_t casters = 0;
	for (const auto& view : m_shadowCasters) casters += static_cast<uint32_t>(view.size());
	stats.shadowCasters = casters;
	stats.partitionCulledMeshes = culling.partitionCulled;
	stats.foliageChunkDraws = culling.foliageChunksDrawn;
	stats.foliageInstances = culling.foliageInstances;
	stats.foliageImpostors = culling.foliageImpostors;
	stats.lights = m_lastLightCount;
	m_lastFrameStats = stats;
}
}  // namespace bird
