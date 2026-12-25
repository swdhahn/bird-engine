#include "VKFoliageRenderer.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <limits>

#include "../../diagnostics/Profiler.h"
#include "../../foliage/FoliagePrototype.h"
#include "../../foliage/FoliageSystem.h"
#include "../../foliage/ImpostorAtlas.h"
#include "../../platform/Log.h"
#include "../../scene/Camera.h"
#include "../../util/ResourceManager.h"
#include "../generic/FrameStats.h"
#include "VKContext.h"
#include "VKDrawCommands.h"
#include "VKMesh.h"
#include "VKTexture.h"
#include "passes/VKGBufferPass.h"
#include "passes/VKShadowPass.h"

namespace bird::vk {

namespace {

constexpr uint32_t kInstanceStride = sizeof(FoliageInstanceGpu);
constexpr uint32_t kInstanceBinding = VKMesh::kStreamCount;
constexpr uint32_t kOffsetBinding = kInstanceBinding + 1;
/** Attribute locations in include/foliage_vertex.glsl. */
constexpr uint32_t kFirstInstanceLocation = 7;
constexpr uint32_t kOffsetLocation = 11;

const foliage::ShaderPaths kBakeShaders = {
		"assets/shaders/impostor_bake.vert", "assets/shaders/impostor_bake.frag"};
const foliage::ShaderPaths kTrampleShaders = {
		"assets/shaders/passthrough.vert", "assets/shaders/foliage_trample.frag"};

/** Layout of a mesh's streams with instances; one object per mask. */
const VKVertexLayout& instancedLayout(uint32_t streamMask) {
	static const auto layouts = [] {
		std::array<std::unique_ptr<VKVertexLayout>, 1u << VKMesh::kStreamCount> all;
		for (uint32_t mask = 0; mask < all.size(); mask++) {
			auto bindings = meshVertexBindings(mask);
			bindings.push_back(
					{kInstanceBinding, kInstanceStride, VK_VERTEX_INPUT_RATE_INSTANCE});
			// One offset for all instances of a draw.
			bindings.push_back({kOffsetBinding, 0, VK_VERTEX_INPUT_RATE_VERTEX});
			auto attributes = meshVertexAttributes(mask);
			const uint32_t first = kFirstInstanceLocation;
			attributes.push_back({first, kInstanceBinding, VK_FORMAT_R32G32B32_SFLOAT,
					offsetof(FoliageInstanceGpu, position)});
			attributes.push_back({first + 1, kInstanceBinding, VK_FORMAT_R16G16B16A16_SNORM,
					offsetof(FoliageInstanceGpu, rotation)});
			attributes.push_back({first + 2, kInstanceBinding, VK_FORMAT_R16G16_SFLOAT,
					offsetof(FoliageInstanceGpu, scaleRank)});
			attributes.push_back({first + 3, kInstanceBinding, VK_FORMAT_R8G8B8A8_UNORM,
					offsetof(FoliageInstanceGpu, variation)});
			attributes.push_back({kOffsetLocation, kOffsetBinding, VK_FORMAT_R32G32B32_SFLOAT, 0});
			all[mask] = std::make_unique<VKVertexLayout>(
					std::move(bindings), std::move(attributes));
		}
		return all;
	}();
	return *layouts[streamMask & (layouts.size() - 1)];
}

}  // namespace

VKFoliageRenderer::VKFoliageRenderer(VKContext& context, ResourceManager& resources)
	: m_context(context),
	  m_resources(resources),
	  m_impostorQuad(foliage::buildImpostorQuad()),
	  m_culler(context) {}

void VKFoliageRenderer::release(FoliageSystem* system) {
	m_systems.erase(system);
}

const VKShader& VKFoliageRenderer::program(const foliage::ShaderPaths& paths) const {
	auto found = m_programs.find(paths);
	if (found == m_programs.end()) {
		found = m_programs.emplace(paths, m_resources.loadShader(paths.vertex, paths.fragment))
						.first;
	}
	return static_cast<const VKShader&>(*found->second);
}

// --------------------------------------------------------------- frame

void VKFoliageRenderer::uploadInstances(FoliageSystem& system, uint32_t id, PrototypeGpu& entry) {
	const uint32_t needed = system.gpuCapacity(id);
	const uint64_t layer = system.layerIdentity(id);
	if (needed == 0) {
		entry.instances.reset();
		return;
	}
	if (!entry.instances || needed > entry.capacity || layer != entry.layer) {
		// Contents already on screen must not disappear while the buffer grows.
		const bool growing = entry.instances && layer == entry.layer;
		// Grow geometrically, so steady edits rarely reallocate.
		const uint32_t wanted =
				growing ? std::max(needed, entry.capacity + entry.capacity / 2) : needed;
		entry.capacity = (wanted / kBufferGranularity + 1) * kBufferGranularity;
		entry.instances = std::make_unique<VKStorage>(m_context.device(),
				VkDeviceSize{entry.capacity} * kInstanceStride,
				VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
				VKMemoryKind::Device);
		entry.layer = layer;
		entry.ready = growing;
		system.queueAllUploads(id);
	}
	uint32_t unlimited = std::numeric_limits<uint32_t>::max();
	const bool finished = system.flushGpuChanges(
			id,
			[&](uint32_t offset, const FoliageInstanceGpu* records, uint32_t count) {
				const VkDeviceSize size = VkDeviceSize{count} * kInstanceStride;
				m_context.uploads().updateBuffer(
						*entry.instances, records, size, VkDeviceSize{offset} * kInstanceStride);
				frame_stats::recordUpload(size);
			},
			entry.ready ? unlimited : m_uploadBudget);
	entry.ready = entry.ready || finished;
}

void VKFoliageRenderer::syncSystem(VKCommands& commands, FoliageSystem& system, SystemGpu& gpu) {
	PROFILE_SCOPE("FoliageUpload");
	const uint32_t count = system.getPrototypeCount();
	gpu.prototypes.resize(count);
	gpu.impostorReady.assign(count, false);
	for (uint32_t id = 0; id < count; id++) {
		PrototypeGpu& entry = gpu.prototypes[id];
		entry.prototype = system.prototypeOrNull(id);
		if (!entry.prototype) continue;
		uploadInstances(system, id, entry);
		gpu.impostorReady[id] = ensureImpostor(commands, system.getPrototype(id));
	}
	gpu.offset = Vector3(system.getOrigin() - m_frame.renderOrigin);
	gpu.offsetStream = m_context.frames().memory().vertices(&gpu.offset, sizeof(gpu.offset));
}

void VKFoliageRenderer::prepareFrame(VKCommands& commands,
		const std::vector<FoliageSystem*>& systems, const FoliageFrameInfo& frame,
		const WorldEnvironment& environment, const ShadowPlan& shadows, CullingStats& stats) {
	m_frame = frame;
	m_culler.beginFrame();
	m_uploadBudget = kUploadsPerFrame;
	m_cameraView.runs.clear();
	m_shadowViews.resize(shadows.views.size());
	for (View& view : m_shadowViews) view.runs.clear();
	finishBake();
	const bool updateMap = m_trample.advance(systems, frame);
	if (systems.empty()) return;

	bool createdBuffers = false;
	for (FoliageSystem* system : systems) {
		// A system's first upload can be megabytes: spread them over frames.
		if (m_systems.find(system) == m_systems.end()) {
			if (createdBuffers) continue;
			createdBuffers = true;
		}
		syncSystem(commands, *system, m_systems[system]);
	}
	const WindUBOData wind = foliage::buildWindBlock(environment, frame, m_trample);
	commands.bindBlock(
			UBO_BINDING_WIND, m_context.frames().memory().uniform(&wind, sizeof(wind)));
	if (updateMap) updateTrample(commands);

	prepareView(m_cameraView, foliage::cameraView(frame), frame.viewProjection, &stats);
	for (size_t i = 0; i < shadows.views.size(); i++) {
		const ShadowView& shadow = shadows.views[i];
		prepareView(m_shadowViews[i], foliage::shadowView(frame, shadow.frustum),
				shadow.viewProjection, nullptr);
	}
	m_culler.dispatch(commands);
}

void VKFoliageRenderer::updateTrample(VKCommands& commands) {
	if (!m_trampleMaps[0]) {
		VKSampling sampling;
		sampling.clampToEdge = true;
		VKImageDescription description;
		description.extent = {
				foliage::TrampleRegion::kResolution, foliage::TrampleRegion::kResolution, 1};
		description.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		description.sampler = m_context.samplers().get(sampling);
		for (auto& map : m_trampleMaps) {
			map = std::make_unique<VKImage>(m_context.device(), description);
		}
	}
	VKImage& previous = *m_trampleMaps[m_trampleCurrent];
	m_trampleCurrent = 1 - m_trampleCurrent;
	VKImage& current = *m_trampleMaps[m_trampleCurrent];
	commands.transition(previous, VKUse::Sampled);
	VKRenderPass pass;
	pass.colors.resize(1);
	pass.colors[0].image = &current;
	pass.colors[0].discard = true;
	commands.beginRendering(pass);
	commands.setState({});
	const VKShader& update = program(kTrampleShaders);
	commands.bindProgram(update);
	commands.pushConstants(m_trample.updateConstants());
	commands.bindTexture(0, previous.sampled());
	drawFullscreenQuad(commands, update);
	commands.endRendering();
	commands.transition(current, VKUse::Sampled);
	commands.bindTexture(SAMPLER_BINDING_TRAMPLE, current.sampled());
}

// ----------------------------------------------------------- impostors

bool VKFoliageRenderer::ensureImpostor(
		VKCommands& commands, const std::shared_ptr<FoliagePrototype>& prototype) {
	if (prototype->getImpostorMode() == FoliageImpostorMode::None) return false;
	std::shared_ptr<ImpostorAtlas> atlas = prototype->_impostorAtlas();
	if (!atlas) {
		// Others wait for the bake under way before they look for a file, which
		// they would otherwise do in every frame.
		if (m_bake) return false;
		atlas = impostor::readCached(*prototype);
		if (!atlas) {
			try {
				startBake(commands, prototype);
			} catch (const std::exception& error) {
				platform::log(platform::LogLevel::Error,
						std::string("Foliage impostor bake failed: ") + error.what());
				prototype->setImpostorMode(FoliageImpostorMode::None);
			}
			return false;
		}
		prototype->_setImpostorAtlas(atlas);
	}
	impostor::createTextures(*atlas);
	return true;
}

void VKFoliageRenderer::startBake(
		VKCommands& commands, const std::shared_ptr<FoliagePrototype>& prototype) {
	const VKShader& shader = program(kBakeShaders);
	Bake bake;
	bake.prototype = prototype;
	bake.atlas = impostor::createAtlas(*prototype);
	bake.path = impostor::cachePath(*prototype);
	bake.frame = m_context.frames().number();
	const ImpostorAtlas& atlas = *bake.atlas;
	const uint32_t size = atlas.atlasSize();

	VKImageDescription description;
	description.extent = {size, size, 1};
	description.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	VKImage albedo(m_context.device(), description);
	VKImage normal(m_context.device(), description);
	description.format = VK_FORMAT_D32_SFLOAT;
	description.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	VKImage depth(m_context.device(), description);

	VKRenderPass pass;
	pass.colors.resize(2);
	pass.colors[0].image = &albedo;
	pass.colors[1].image = &normal;
	for (VKTarget& target : pass.colors) target.clear = true;
	pass.depth.image = &depth;
	pass.depth.clear = true;
	pass.depth.clearValue.depthStencil = {1.0f, 0};
	commands.beginRendering(pass);
	commands.setState(gBufferState());
	const auto& meshes = prototype->getLodMeshes(0);
	const float side = static_cast<float>(atlas.frameSize);
	for (uint32_t y = 0; y < atlas.framesPerSide; y++) {
		for (uint32_t x = 0; x < atlas.framesPerSide; x++) {
			commands.setViewport(
					static_cast<float>(x) * side, static_cast<float>(y) * side, side, side);
			ImpostorBakePushConstants push{
					impostor::frameViewProjection(atlas, x, y), Vector4(0.0f)};
			for (uint32_t i = 0; i < meshes.size(); i++) {
				Material* material = prototype->materialFor(0, i);
				if (material == nullptr) continue;
				bindMaterial(commands, *material);
				commands.bindProgram(shader);
				const auto* coordinates = meshes[i]->getTextureCoordBuffer();
				push.options.x =
						coordinates && coordinates->getBufferSize() > 0 ? 1.0f : 0.0f;
				commands.pushConstants(push);
				drawMesh(commands, shader, *meshes[i]);
			}
		}
	}
	commands.endRendering();

	commands.transition({{&albedo, VKUse::CopySource}, {&normal, VKUse::CopySource}});
	const auto readBack = [&](VKImage& image) {
		auto pixels = std::make_unique<VKStorage>(m_context.device(),
				VkDeviceSize{size} * size * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				VKMemoryKind::Readback);
		VkBufferImageCopy region{};
		region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		region.imageExtent = {size, size, 1};
		vkCmdCopyImageToBuffer(commands.handle(), image.handle(),
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pixels->handle(), 1, &region);
		return pixels;
	};
	bake.albedo = readBack(albedo);
	bake.normal = readBack(normal);
	commands.bufferBarrier(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
			VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
	m_bake = std::move(bake);
}

void VKFoliageRenderer::finishBake() {
	// A frame begins once the GPU has finished the one kFramesInFlight before.
	if (!m_bake || m_context.frames().number() < m_bake->frame + VKFrames::kFramesInFlight) {
		return;
	}
	const Bake bake = std::move(*m_bake);
	m_bake.reset();
	const auto read = [](const VKStorage& source, std::vector<uint8_t>& pixels) {
		source.invalidate();
		std::memcpy(pixels.data(), source.mapped(), pixels.size());
	};
	read(*bake.albedo, bake.atlas->albedo);
	read(*bake.normal, bake.atlas->normal);
	impostor::writeCached(bake.path, *bake.atlas);
	const std::shared_ptr<FoliagePrototype> prototype = bake.prototype.lock();
	const bool wanted = prototype && prototype->getImpostorMode() == bake.atlas->mode &&
						prototype->getImpostorFrameSize() == bake.atlas->frameSize;
	if (wanted) prototype->_setImpostorAtlas(bake.atlas);
}

// ---------------------------------------------------------------- views

void VKFoliageRenderer::prepareView(View& view, const FoliageView& culling,
		const Matrix4& viewProjection, CullingStats* stats) {
	view.viewProjection = viewProjection;
	view.shadow = culling.shadow;
	view.draws.resize(m_systems.size());
	uint64_t instances = 0;
	size_t index = 0;
	for (const auto& [system, gpu] : m_systems) {
		std::vector<FoliageDraw>& draws = view.draws[index++];
		draws.clear();
		system->buildDrawList(culling, gpu.impostorReady, draws, stats);
		for (const FoliageDrawBatch& batch : foliage::batchDraws(draws)) {
			const FoliageDraw& first = draws[batch.first];
			if (first.prototype >= gpu.prototypes.size()) continue;
			const PrototypeGpu& entry = gpu.prototypes[first.prototype];
			if (!entry.prototype || !entry.instances || !entry.ready) continue;
			Run run{&gpu, &entry, &first, batch.count, 0};
			for (size_t i = 0; i < run.drawCount; i++) run.instances += run.draws[i].instanceCount;
			instances += run.instances;
			view.runs.push_back(run);
		}
	}
	view.gpuCulled = instances >= kMinimumGpuCulledInstances;
	if (!view.gpuCulled) return;
	for (Run& run : view.runs) {
		const FoliagePrototype& prototype = *run.entry->prototype;
		foliage::CullRun cull;
		cull.draws = run.draws;
		cull.drawCount = run.drawCount;
		cull.indexCounts = foliage::drawnIndexCounts(prototype, run.draws[0].lod);
		cull.frustum = culling.frustum;
		cull.cameraPosition = m_frame.cameraPosition;
		cull.systemOrigin = run.system->offset;
		cull.bounds = foliage::cullBounds(prototype, run.draws[0]);
		run.culled = m_culler.add(*run.entry->instances, cull);
	}
}

void VKFoliageRenderer::submitRun(VKCommands& commands, const View& view, const Run& run,
		const VKShader& program, const Mesh& mesh, uint32_t meshIndex) const {
	const auto& source = static_cast<const VKMesh&>(mesh);
	const uint32_t streams = source.streamMask() & program.vertexInputMask();
	commands.setVertexLayout(instancedLayout(streams));
	source.bind(commands, streams);
	commands.bindVertexBuffer(
			kOffsetBinding, run.system->offsetStream.buffer, run.system->offsetStream.offset);
	const uint32_t indices = source.indexCount();
	if (view.gpuCulled) {
		m_culler.draw(commands, run.culled, meshIndex, kInstanceBinding);
		// The surviving count stays on the GPU; the chunks' total bounds it.
		frame_stats::recordDraw(indices / 3 * run.instances);
		return;
	}
	commands.bindVertexBuffer(kInstanceBinding, run.entry->instances->handle());
	for (size_t i = 0; i < run.drawCount; i++) {
		const FoliageDraw& draw = run.draws[i];
		commands.drawIndexed(indices, draw.instanceCount, 0, draw.firstInstance);
		frame_stats::recordDraw(uint64_t{indices / 3} * draw.instanceCount);
	}
}

void VKFoliageRenderer::drawRun(VKCommands& commands, const View& view, const Run& run,
		VKRenderState& state) const {
	const FoliageDraw& first = run.draws[0];
	const FoliagePrototype& prototype = *run.entry->prototype;
	const bool isImpostor = first.lod == FOLIAGE_IMPOSTOR_LOD;
	const auto& atlas = prototype._impostorAtlas();
	if (isImpostor && (!atlas || !atlas->albedoTexture)) return;
	const FoliagePushConstants push = foliage::pushConstants(
			prototype, first, view.viewProjection, m_frame.cameraPosition);
	if (isImpostor) {
		const VKShader& shader = program(foliage::impostorShaders());
		commands.bindProgram(shader);
		commands.pushConstants(push);
		commands.bindTexture(0, sampledImage(*atlas->albedoTexture));
		commands.bindTexture(1, sampledImage(*atlas->normalTexture));
		state.cull = VKCull::None;
		commands.setState(state);
		submitRun(commands, view, run, shader, *m_impostorQuad, 0);
		return;
	}
	const auto& meshes = prototype.getLodMeshes(first.lod);
	for (uint32_t i = 0; i < meshes.size(); i++) {
		Material* material = prototype.materialFor(first.lod, i);
		if (material == nullptr || foliage::indexCount(*meshes[i]) == 0) continue;
		const VKShader& shader = program(foliage::meshShaders(prototype, material, view.shadow));
		bindMaterial(commands, *material);
		commands.bindProgram(shader);
		commands.pushConstants(push);
		state.cull = materialCull(*material);
		commands.setState(state);
		submitRun(commands, view, run, shader, *meshes[i], i);
	}
}

void VKFoliageRenderer::drawView(
		VKCommands& commands, const View& view, VKRenderState state) const {
	if (view.runs.empty()) return;
	PROFILE_SCOPE("FoliageSubmit");
	for (const Run& run : view.runs) drawRun(commands, view, run, state);
}

void VKFoliageRenderer::drawGBuffer(VKCommands& commands) const {
	drawView(commands, m_cameraView, gBufferState());
}

void VKFoliageRenderer::drawShadowView(VKCommands& commands, size_t view) const {
	drawView(commands, m_shadowViews.at(view), shadowCasterState());
}

}  // namespace bird::vk
