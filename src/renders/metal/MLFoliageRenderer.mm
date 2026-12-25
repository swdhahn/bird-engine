#include "MLFoliageRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <stdexcept>

#include "../../diagnostics/Profiler.h"
#include "../../foliage/FoliageInteractor.h"
#include "../../foliage/FoliageMaterial.h"
#include "../../foliage/FoliagePrototype.h"
#include "../../foliage/FoliageSystem.h"
#include "../../foliage/ImpostorAtlas.h"
#include "../../platform/Log.h"
#include "../../scene/Camera.h"
#include "../../util/ResourceManager.h"
#include "../generic/FrameStats.h"
#include "MLDrawCommands.h"

namespace bird::metal {

namespace {

constexpr uint8_t kInstanceStride = sizeof(FoliageInstanceGpu);
constexpr uint32_t kTrampleResolution = 256;
constexpr const char* kImpostorVertex = "assets/shaders/foliage_impostor.vert";
constexpr const char* kImpostorFragment = "assets/shaders/foliage_impostor.frag";
constexpr const char* kShadowFragment = "assets/shaders/foliage_shadow.frag";
constexpr const char* kBakeVertex = "assets/shaders/impostor_bake.vert";
constexpr const char* kBakeFragment = "assets/shaders/impostor_bake.frag";
constexpr const char* kTrampleVertex = "assets/shaders/passthrough.vert";
constexpr const char* kTrampleFragment = "assets/shaders/foliage_trample.frag";

std::shared_ptr<Mesh> buildImpostorQuad() {
	auto positions = std::make_unique<float[]>(12);
	const float corners[12] = {
			-1.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f, -1.0f, 1.0f, 0.0f};
	std::memcpy(positions.get(), corners, sizeof(corners));
	auto indices = std::make_unique<uint32_t[]>(6);
	const uint32_t order[6] = {0, 1, 2, 0, 2, 3};
	std::memcpy(indices.get(), order, sizeof(order));
	return MeshBuilder()
			.setIndexBuffer(BufferBuilder<uint32_t>(BUFFER_STAGED | BUFFER_ELEMENT_ARRAY)
									.data(std::move(indices), 6)
									.build())
			.setVertexBuffer(BufferBuilder<float>(BUFFER_STAGED | BUFFER_ARRAY)
									 .data(std::move(positions), 12)
									 .build())
			.build();
}

std::shared_ptr<Texture> atlasTexture(
		const std::vector<uint8_t>& pixels, uint32_t size, bool srgb) {
	// Texture takes ownership of a new[] buffer; the atlas keeps its own pixels.
	auto* copy = new uint8_t[pixels.size()];
	std::memcpy(copy, pixels.data(), pixels.size());
	TextureBuilder builder(copy, size, size, FORMAT_8RGBA);
	builder.generateMipMaps().clampToEdge();
	if (srgb) builder.srgb();
	return builder.build();
}

std::shared_ptr<Texture> colorTarget(uint32_t size) {
	return TextureBuilder(size, size, FORMAT_8RGBA).clampToEdge().build();
}

float canopyRadius(const FoliagePrototype& prototype) {
	const AABB& bounds = prototype.getLocalBounds();
	if (bounds.isEmpty()) return 1.0f;
	return std::max(std::max(std::abs(bounds.min.x), std::abs(bounds.max.x)),
			std::max(std::abs(bounds.min.z), std::abs(bounds.max.z)));
}

Vector4 densityVector(const FoliagePrototype& prototype) {
	return Vector4(prototype.getDensityStart(), prototype.getDensityEnd(),
			prototype.getDensityFloor(), prototype.getDensityFadeWidth());
}

uint32_t capacityOf(id<MTLBuffer> buffer) {
	return static_cast<uint32_t>(buffer.length / kInstanceStride);
}

/** Copies a color target into CPU memory; waits for the GPU. */
std::vector<uint8_t> readPixels(id<MTLTexture> texture) {
	MLContext& context = MLContext::current();
	const size_t rowBytes = texture.width * 4;
	const size_t bytes = rowBytes * texture.height;
	id<MTLBuffer> buffer = [context.device() newBufferWithLength:bytes
														 options:MTLResourceStorageModeShared];
	id<MTLBlitCommandEncoder> copy = [context.commandBuffer() blitCommandEncoder];
	[copy copyFromTexture:texture
						 sourceSlice:0
						 sourceLevel:0
						sourceOrigin:MTLOriginMake(0, 0, 0)
						  sourceSize:MTLSizeMake(texture.width, texture.height, 1)
							toBuffer:buffer
				   destinationOffset:0
			  destinationBytesPerRow:rowBytes
			destinationBytesPerImage:bytes];
	[copy endEncoding];
	context.finish();
	const auto* pixels = static_cast<const uint8_t*>(buffer.contents);
	return std::vector<uint8_t>(pixels, pixels + bytes);
}

void setInstanceStreams(MLRenderEncoder& encoder, const MLSlice& instances) {
	const auto stream = [&](uint32_t index, size_t offset, MTLVertexFormat format) {
		encoder.setStream(attribute::kFirstInstance + index, instances.at(offset),
				{static_cast<uint8_t>(format), kInstanceStride, true});
	};
	stream(0, offsetof(FoliageInstanceGpu, position), MTLVertexFormatFloat3);
	stream(1, offsetof(FoliageInstanceGpu, rotation), MTLVertexFormatShort4Normalized);
	stream(2, offsetof(FoliageInstanceGpu, scaleRank), MTLVertexFormatHalf2);
	stream(3, offsetof(FoliageInstanceGpu, variation), MTLVertexFormatUChar4Normalized);
}

}  // namespace

MLFoliageRenderer::MLFoliageRenderer(ResourceManager& resources)
	: m_resources(resources),
	  m_windBlock(BufferBuilder<WindUBOData>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
						  .data(std::make_unique<WindUBOData[]>(1), 1)
						  .bindingPoint(UBO_BINDING_WIND)
						  .build()),
	  m_impostorQuad(buildImpostorQuad()),
	  m_untrampled(TextureBuilder(new uint8_t[4]{128, 128, 0, 255}, 1, 1, FORMAT_8RGBA)
						   .filterNearest()
						   .build()) {}

MLFoliageRenderer::~MLFoliageRenderer() = default;

void MLFoliageRenderer::release(FoliageSystem* system) {
	const auto found = m_systems.find(system);
	if (found == m_systems.end()) return;
	for (PrototypeGpu& prototype : found->second.prototypes) recycleBuffer(prototype);
	m_systems.erase(found);
	// The views of the last frame refer to the system.
	m_cameraView.runs.clear();
	m_shadowViews.clear();
}

MLShader& MLFoliageRenderer::program(const std::string& vertex, const std::string& fragment) {
	const auto key = std::make_pair(vertex, fragment);
	auto found = m_programs.find(key);
	if (found == m_programs.end()) {
		found = m_programs.emplace(key, m_resources.loadShader(vertex, fragment)).first;
	}
	return native(*found->second);
}

MLShader& MLFoliageRenderer::meshProgram(
		const FoliagePrototype& prototype, Material* material, bool shadow) {
	const auto* foliage = dynamic_cast<FoliageMaterial*>(material);
	const std::string& vertex =
			foliage ? foliage->getVertexShaderPath() : prototype.getVertexShader();
	if (shadow) return program(vertex, kShadowFragment);
	return program(vertex,
			foliage ? foliage->getFragmentShaderPath() : FoliageMaterial::kDefaultFragmentShader);
}

// ------------------------------------------------------------- instances

void MLFoliageRenderer::recycleBuffer(PrototypeGpu& entry) {
	if (entry.instances != nil) m_freeBuffers.push_back(entry.instances);
	entry.instances = nil;
	if (m_freeBuffers.size() > kMaxFreeBuffers) m_freeBuffers.erase(m_freeBuffers.begin());
}

void MLFoliageRenderer::acquireBuffer(PrototypeGpu& entry, uint32_t records) {
	// Allocating megabytes as cells stream costs time, so cells inherit the
	// buffers of unloaded ones.
	auto best = m_freeBuffers.end();
	for (auto it = m_freeBuffers.begin(); it != m_freeBuffers.end(); ++it) {
		const uint32_t capacity = capacityOf(*it);
		if (capacity < records || capacity / 2 > std::max(records, kBufferGranularity)) continue;
		if (best == m_freeBuffers.end() || capacity < capacityOf(*best)) best = it;
	}
	if (best != m_freeBuffers.end()) {
		entry.instances = *best;
		m_freeBuffers.erase(best);
		return;
	}
	const size_t capacity = (size_t{records} / kBufferGranularity + 1) * kBufferGranularity;
	entry.instances =
			[MLContext::current().device() newBufferWithLength:capacity * kInstanceStride
													   options:MTLResourceStorageModePrivate];
	if (entry.instances == nil) throw std::runtime_error("MLFoliageRenderer: out of memory");
	entry.instances.label = @"Foliage instances";
}

void MLFoliageRenderer::uploadInstances(FoliageSystem& system, uint32_t id, PrototypeGpu& entry) {
	const uint32_t needed = system.gpuCapacity(id);
	const uint64_t layer = system.layerIdentity(id);
	if (needed == 0) {
		recycleBuffer(entry);
		return;
	}
	const uint32_t capacity = capacityOf(entry.instances);
	if (needed > capacity || layer != entry.layer) {
		const bool growing = entry.instances != nil && layer == entry.layer;
		// Grow geometrically, so steady edits rarely reallocate.
		const uint32_t wanted = growing ? std::max(needed, capacity + capacity / 2) : needed;
		recycleBuffer(entry);
		acquireBuffer(entry, wanted);
		entry.layer = layer;
		system.queueAllUploads(id);
		// Contents already on screen must not disappear while the buffer grows.
		entry.ready = growing;
	}
	MLContext& context = MLContext::current();
	uint32_t unlimited = std::numeric_limits<uint32_t>::max();
	const bool finished = system.flushGpuChanges(
			id,
			[&](uint32_t offset, const FoliageInstanceGpu* records, uint32_t count) {
				const size_t bytes = size_t{count} * kInstanceStride;
				const MLSlice staged = context.arena().upload(records, bytes);
				[context.uploads() copyFromBuffer:staged.buffer
									 sourceOffset:staged.offset
										 toBuffer:entry.instances
								destinationOffset:size_t{offset} * kInstanceStride
											 size:bytes];
				frame_stats::recordUpload(bytes);
			},
			entry.ready ? unlimited : m_uploadBudget);
	entry.ready = entry.ready || finished;
}

void MLFoliageRenderer::syncSystem(FoliageSystem& system, SystemGpu& gpu) {
	PROFILE_SCOPE("FoliageUpload");
	const uint32_t count = system.getPrototypeCount();
	for (size_t i = count; i < gpu.prototypes.size(); i++) recycleBuffer(gpu.prototypes[i]);
	gpu.prototypes.resize(count);
	gpu.impostorReady.assign(count, false);
	for (uint32_t id = 0; id < count; id++) {
		PrototypeGpu& entry = gpu.prototypes[id];
		FoliagePrototype* prototype = system.prototypeOrNull(id);
		entry.prototype = prototype;
		if (prototype == nullptr) continue;
		uploadInstances(system, id, entry);
		gpu.impostorReady[id] = ensureImpostor(*prototype);
	}
}

// ----------------------------------------------------------------- frame

void MLFoliageRenderer::prepareFrame(const std::vector<FoliageSystem*>& systems,
		const FoliageFrameInfo& frame, const std::vector<ShadowView>& shadowViews,
		const WorldEnvironment& environment, CullingStats& stats) {
	m_frame = frame;
	m_culler.beginFrame();
	m_impostorBaked = false;
	m_uploadBudget = kUploadsPerFrame;
	m_cameraView.runs.clear();
	m_shadowViews.resize(shadowViews.size());
	for (View& view : m_shadowViews) view.runs.clear();
	if (systems.empty()) {
		m_trampleActive = false;
		return;
	}

	std::vector<FoliageSystem*> present;
	const FoliageSystem* trampler = nullptr;
	bool created = false;
	for (FoliageSystem* system : systems) {
		// The first system that enables trampling decides the region's extent.
		if (trampler == nullptr && system->isTrampleEnabled()) trampler = system;
		// A system's first upload can be megabytes: spread them over frames.
		if (m_systems.find(system) == m_systems.end()) {
			if (created) continue;
			created = true;
		}
		SystemGpu& gpu = m_systems[system];
		syncSystem(*system, gpu);
		gpu.offset = Vector3(system->getOrigin() - frame.renderOrigin);
		present.push_back(system);
	}

	updateTrampleRegion(trampler);
	uploadWind(environment);
	if (trampler != nullptr) renderTrample(*trampler);

	m_cameraView.viewProjection = frame.viewProjection;
	m_cameraView.frustum = frame.frustum;
	collect(present, m_cameraView, &stats);
	for (size_t i = 0; i < shadowViews.size(); i++) {
		m_shadowViews[i].viewProjection = shadowViews[i].viewProjection;
		m_shadowViews[i].frustum = shadowViews[i].frustum;
		m_shadowViews[i].shadow = true;
		collect(present, m_shadowViews[i], nullptr);
	}
	m_culler.dispatch();
}

void MLFoliageRenderer::collect(
		const std::vector<FoliageSystem*>& systems, View& view, CullingStats* stats) {
	view.draws.clear();
	view.instances = 0;
	FoliageView request;
	request.origin = m_frame.renderOrigin;
	request.frustum = view.frustum;
	request.cameraPosition = m_frame.cameraPosition;
	request.projectionScale = m_frame.projectionScale;
	request.shadow = view.shadow;
	for (FoliageSystem* system : systems) {
		const SystemGpu& gpu = m_systems.at(system);
		m_drawScratch.clear();
		system->buildDrawList(request, gpu.impostorReady, m_drawScratch, stats);
		for (const FoliageDrawBatch& batch : foliage::batchDraws(m_drawScratch)) {
			const auto first = m_drawScratch.begin() + batch.first;
			if (first->prototype >= gpu.prototypes.size()) continue;
			const PrototypeGpu& entry = gpu.prototypes[first->prototype];
			if (entry.prototype == nullptr || entry.instances == nil || !entry.ready) continue;
			view.runs.push_back({&gpu, &entry, view.draws.size(), batch.count, {}});
			view.draws.insert(view.draws.end(), first, first + batch.count);
			for (auto draw = first; draw != first + batch.count; ++draw) {
				view.instances += draw->instanceCount;
			}
		}
	}
	view.gpuCulled = view.instances >= kMinimumGpuCulledInstances;
	if (view.gpuCulled) addCullRuns(view);
}

void MLFoliageRenderer::addCullRuns(View& view) {
	for (Run& run : view.runs) {
		const FoliageDraw& first = view.draws[run.firstDraw];
		const FoliagePrototype& prototype = *run.entry->prototype;
		FoliageCullRun cull;
		cull.instances = run.entry->instances;
		cull.draws = &first;
		cull.drawCount = run.drawCount;
		cull.frustum = view.frustum;
		cull.cameraPosition = m_frame.cameraPosition;
		cull.systemOrigin = run.system->offset;
		// Interactors and trampling bend a plant by less than half its height.
		const float bend = 0.5f * prototype.getHeight() *
						   std::clamp(prototype.getInteractionStrength(), 0.0f, 1.0f);
		cull.lodBand = Vector4(first.bandNear, first.bandFar, prototype.getCrossfadeWidth(),
				prototype.getSwayAmplitude() + bend);
		cull.density = densityVector(prototype);
		cull.sphere = Vector4(prototype.getLocalBounds().center(), prototype.getBoundingRadius());
		if (first.lod == FOLIAGE_IMPOSTOR_LOD) {
			if (const auto& atlas = prototype._impostorAtlas()) {
				cull.sphere = Vector4(atlas->center, 1.4143f * atlas->radius);	// a quad's corner
			}
			cull.indexCounts = {native(*m_impostorQuad).indexCount()};
		} else {
			for (const auto& mesh : prototype.getLodMeshes(first.lod)) {
				cull.indexCounts.push_back(native(*mesh).indexCount());
			}
		}
		run.culled = m_culler.add(cull);
	}
}

// ------------------------------------------------------ wind and trampling

void MLFoliageRenderer::updateTrampleRegion(const FoliageSystem* trampler) {
	m_trampleActive = trampler != nullptr;
	const Vector3 moved(m_trampleOrigin - m_frame.renderOrigin);
	m_tramplePreviousMin = m_trampleMin + Vector2(moved.x, moved.z);
	m_trampleOrigin = m_frame.renderOrigin;
	if (!m_trampleActive) {
		m_trampleValid = false;
		return;
	}
	const float extent = trampler->getTrampleExtent();
	if (extent != m_trampleExtent) m_trampleValid = false;
	m_trampleExtent = extent;
	const float texel = extent / static_cast<float>(kTrampleResolution);
	const Vector2 center(m_frame.cameraPosition.x, m_frame.cameraPosition.z);
	m_trampleMin = glm::floor((center - 0.5f * extent) / texel) * texel;
}

void MLFoliageRenderer::renderTrample(const FoliageSystem& trampler) {
	for (std::shared_ptr<Texture>& target : m_trample) {
		if (target) continue;
		target = colorTarget(kTrampleResolution);
		// Untouched ground, before anything samples it.
		MLRenderEncoder clear(MLPassBuilder().color(native(*target).storage(), MTLLoadActionClear,
									  MTLClearColorMake(128 / 255.0, 128 / 255.0, 0.0, 1.0)),
				"Trample clear");
	}
	TramplePushConstants push{};
	push.region = Vector4(m_trampleMin.x, m_trampleMin.y, m_trampleExtent,
			std::exp(-std::max(m_frame.deltaSeconds, 0.0f) / trampler.getTrampleRecoveryTime()));
	const Vector2 shift = m_trampleValid
								  ? (m_trampleMin - m_tramplePreviousMin) / m_trampleExtent
								  : Vector2(4.0f);	// outside: start empty
	push.shift = Vector4(shift, 0.0f, 0.0f);

	bindTexture(0, *m_trample[m_trampleCurrent]);
	m_trampleCurrent = 1 - m_trampleCurrent;
	MLShader& update = program(kTrampleVertex, kTrampleFragment);
	update.setPushConstants(&push, sizeof(push));
	MLRenderEncoder encoder(MLPassBuilder().color(native(*m_trample[m_trampleCurrent]).storage(),
									MTLLoadActionDontCare),
			"Trample map");
	encoder.setProgram(update);
	encoder.drawFullscreenQuad();
	m_trampleValid = true;
}

void MLFoliageRenderer::uploadWind(const WorldEnvironment& environment) {
	WindUBOData wind{};
	Vector3 direction(environment.windDirection.x, 0.0f, environment.windDirection.z);
	direction =
			glm::length(direction) > 1e-5f ? glm::normalize(direction) : Vector3(1.0f, 0.0f, 0.0f);
	wind.direction = Vector4(direction, std::clamp(environment.windStrength, 0.0f, 4.0f));
	wind.gust = Vector4(std::max(environment.windGustStrength, 0.0f),
			std::max(environment.windGustScale, 1.0f), environment.windGustSpeed,
			std::clamp(environment.windTurbulence, 0.0f, 1.0f));
	wind.trampleRegion =
			Vector4(m_trampleMin.x, m_trampleMin.y, m_trampleExtent, m_trampleActive ? 1.0f : 0.0f);

	// The nearest interactors to the camera reach the shaders.
	std::vector<std::pair<float, FoliageInteractor*>> nearest;
	for (FoliageInteractor* interactor : FoliageInteractor::all()) {
		const Vector3 center(interactor->getWorldCenter() - m_frame.renderOrigin);
		nearest.emplace_back(glm::length(center - m_frame.cameraPosition), interactor);
	}
	std::sort(nearest.begin(), nearest.end(),
			[](const auto& a, const auto& b) { return a.first < b.first; });
	const uint32_t count =
			static_cast<uint32_t>(std::min<size_t>(nearest.size(), WIND_MAX_INTERACTORS));
	for (uint32_t i = 0; i < count; i++) {
		FoliageInteractor* interactor = nearest[i].second;
		wind.interactors[i] = Vector4(
				Vector3(interactor->getWorldCenter() - m_frame.renderOrigin), interactor->getRadius());
		wind.interactorStrength[i / 4][i % 4] = interactor->getStrength();
	}
	wind.interactorInfo = Vector4(static_cast<float>(count), 0.0f, 0.0f, 0.0f);
	m_windBlock->update(&wind, 1, 0);
	m_windBlock->bindToBindingPoint();
}

// ------------------------------------------------------------- impostors

bool MLFoliageRenderer::ensureImpostor(FoliagePrototype& prototype) {
	const FoliageImpostorMode mode = prototype.getImpostorMode();
	if (mode == FoliageImpostorMode::None) return false;
	std::shared_ptr<ImpostorAtlas> atlas = prototype._impostorAtlas();
	if (!atlas) {
		// One bake per frame bounds the hitch when many prototypes appear. The
		// others wait before the cache lookup, which would read files each frame.
		if (m_impostorBaked) return false;
		const uint32_t frameSize = prototype.getImpostorFrameSize();
		const std::string& model = prototype.getLodPath(0);
		if (!model.empty()) {
			auto cached = impostor::readFile(impostor::cachePath(model, mode, frameSize));
			if (cached && cached->mode == mode && cached->frameSize == frameSize) {
				atlas = std::make_shared<ImpostorAtlas>(std::move(*cached));
			}
		}
		if (!atlas) {
			try {
				atlas = bakeImpostor(prototype);
			} catch (const std::exception& error) {
				platform::log(platform::LogLevel::Error,
						std::string("Foliage impostor bake failed: ") + error.what());
				prototype.setImpostorMode(FoliageImpostorMode::None);
				return false;
			}
		}
		prototype._setImpostorAtlas(atlas);
	}
	if (!atlas->albedoTexture) {
		atlas->albedoTexture = atlasTexture(atlas->albedo, atlas->atlasSize(), true);
		atlas->normalTexture = atlasTexture(atlas->normal, atlas->atlasSize(), false);
	}
	return true;
}

std::shared_ptr<ImpostorAtlas> MLFoliageRenderer::bakeImpostor(FoliagePrototype& prototype) {
	const FoliageImpostorMode mode = prototype.getImpostorMode();
	const uint32_t frames = impostor::framesPerSide(mode);
	const uint32_t frameSize = prototype.getImpostorFrameSize();
	const uint32_t size = frames * frameSize;
	const Vector3 center = prototype.getLocalBounds().isEmpty()
								   ? Vector3(0.0f)
								   : prototype.getLocalBounds().center();
	const float radius = prototype.getBoundingRadius() * 1.02f;

	const std::shared_ptr<Texture> albedo = colorTarget(size);
	const std::shared_ptr<Texture> normal = colorTarget(size);
	const std::shared_ptr<Texture> depth = TextureBuilder(size, size, FORMAT_DEPTH32F).build();
	MLShader& bake = program(kBakeVertex, kBakeFragment);
	{
		MLRenderEncoder encoder(
				MLPassBuilder()
						.color(native(*albedo).storage(), MTLLoadActionClear)
						.color(native(*normal).storage(), MTLLoadActionClear)
						.depth(native(*depth).storage(), MTLLoadActionClear, MTLStoreActionDontCare),
				"Impostor bake");
		encoder.setDepth(MLDepthFunc::Less, true);
		encoder.setProgram(bake);
		const auto& meshes = prototype.getLodMeshes(0);
		for (uint32_t frame = 0; frame < frames * frames; frame++) {
			const uint32_t x = frame % frames;
			const uint32_t y = frame / frames;
			const Vector3 direction = impostor::frameDirection(mode, x, y);
			const Vector3 up =
					(mode == FoliageImpostorMode::Octahedral && std::abs(direction.y) > 0.99f)
							? Vector3(0.0f, 0.0f, -1.0f)
							: Vector3(0.0f, 1.0f, 0.0f);
			const Matrix4 view = glm::lookAt(center + direction * (radius * 3.0f), center, up);
			const Matrix4 projection =
					glm::ortho(-radius, radius, -radius, radius, 0.01f, radius * 6.0f);
			ImpostorBakePushConstants push{projection * view, Vector4(0.0f)};
			encoder.setViewport(x * frameSize, y * frameSize, frameSize, frameSize);
			for (uint32_t s = 0; s < meshes.size(); s++) {
				Material* material = prototype.materialFor(0, s);
				if (material == nullptr) continue;
				bindMaterial(*material, encoder);
				encoder.setCull(MLCull::None);
				auto* uvs = meshes[s]->getTextureCoordBuffer();
				push.options.x = uvs != nullptr && uvs->getBufferSize() > 0 ? 1.0f : 0.0f;
				bake.setPushConstants(&push, sizeof(push));
				encoder.draw(native(*meshes[s]));
			}
		}
	}

	auto atlas = std::make_shared<ImpostorAtlas>();
	atlas->mode = mode;
	atlas->framesPerSide = frames;
	atlas->frameSize = frameSize;
	atlas->center = center;
	atlas->radius = radius;
	atlas->albedo = readPixels(native(*albedo).storage());
	atlas->normal = readPixels(native(*normal).storage());
	m_impostorBaked = true;

	// Cached beside the model, so the next start need not bake.
	const std::string& model = prototype.getLodPath(0);
	if (!model.empty()) {
		try {
			impostor::writeFile(impostor::cachePath(model, mode, frameSize), *atlas);
		} catch (const std::exception& error) {
			platform::log(platform::LogLevel::Warning,
					std::string("Foliage impostor cache not written: ") + error.what());
		}
	}
	return atlas;
}

// ----------------------------------------------------------------- draws

void MLFoliageRenderer::drawGBuffer(MLRenderEncoder& encoder) {
	drawView(m_cameraView, encoder);
}

void MLFoliageRenderer::drawShadowView(size_t view, MLRenderEncoder& encoder) {
	if (view < m_shadowViews.size()) drawView(m_shadowViews[view], encoder);
}

void MLFoliageRenderer::drawView(const View& view, MLRenderEncoder& encoder) {
	if (view.runs.empty()) return;
	PROFILE_SCOPE("FoliageSubmit");
	bindTexture(SAMPLER_BINDING_TRAMPLE,
			m_trampleActive && m_trampleValid ? *m_trample[m_trampleCurrent] : *m_untrampled);
	FoliagePushConstants push{};
	push.viewProjection = view.viewProjection;
	for (const Run& run : view.runs) drawRun(view, run, push, encoder);
}

void MLFoliageRenderer::drawRun(const View& view, const Run& run, FoliagePushConstants& push,
		MLRenderEncoder& encoder) {
	const FoliageDraw& first = view.draws[run.firstDraw];
	const FoliagePrototype& prototype = *run.entry->prototype;
	push.lodBand = Vector4(first.bandNear, first.bandFar, prototype.getCrossfadeWidth(),
			prototype.getTranslucency());
	push.density = densityVector(prototype);

	if (first.lod == FOLIAGE_IMPOSTOR_LOD) {
		const auto& atlas = prototype._impostorAtlas();
		if (!atlas || !atlas->albedoTexture) return;
		const float frames = static_cast<float>(atlas->framesPerSide);
		push.prototypeParams =
				Vector4(atlas->mode == FoliageImpostorMode::Octahedral ? -frames : frames,
						atlas->center.x, atlas->center.y, atlas->center.z);
		push.cameraPosition = Vector4(m_frame.cameraPosition, atlas->radius);
		MLShader& shader = program(kImpostorVertex, kImpostorFragment);
		shader.setPushConstants(&push, sizeof(push));
		encoder.setProgram(shader);
		bindTexture(0, *atlas->albedoTexture);
		bindTexture(1, *atlas->normalTexture);
		encoder.setCull(MLCull::None);
		submitRun(view, run, *m_impostorQuad, 0, encoder);
		return;
	}

	push.prototypeParams = Vector4(prototype.getHeight(), prototype.getSwayAmplitude(),
			canopyRadius(prototype), prototype.getInteractionStrength());
	push.cameraPosition = Vector4(m_frame.cameraPosition, 0.0f);
	const auto& meshes = prototype.getLodMeshes(first.lod);
	for (uint32_t s = 0; s < meshes.size(); s++) {
		Material* material = prototype.materialFor(first.lod, s);
		if (material == nullptr || native(*meshes[s]).indexCount() == 0) continue;
		MLShader& shader = meshProgram(prototype, material, view.shadow);
		shader.setPushConstants(&push, sizeof(push));
		encoder.setProgram(shader);
		bindMaterial(*material, encoder);
		submitRun(view, run, *meshes[s], s, encoder);
	}
}

void MLFoliageRenderer::submitRun(const View& view, const Run& run, const Mesh& mesh,
		uint32_t subMesh, MLRenderEncoder& encoder) {
	const MLMesh& streams = native(mesh);
	const uint32_t indices = streams.indexCount();
	streams.bindStreams(encoder);
	encoder.setConstant(attribute::kInstanceOrigin, Vector4(run.system->offset, 1.0f));
	const auto first = view.draws.begin() + static_cast<ptrdiff_t>(run.firstDraw);
	const auto last = first + static_cast<ptrdiff_t>(run.drawCount);
	if (view.gpuCulled) {
		setInstanceStreams(encoder, m_culler.visible(run.culled));
		encoder.drawIndexedIndirect(streams.indices(), m_culler.command(run.culled, subMesh));
		// The surviving count stays on the GPU; the chunks' total bounds it.
		uint64_t instances = 0;
		for (auto draw = first; draw != last; ++draw) instances += draw->instanceCount;
		frame_stats::recordDraw(indices / 3 * instances);
		return;
	}
	setInstanceStreams(encoder, {run.entry->instances, 0});
	for (auto draw = first; draw != last; ++draw) {
		encoder.drawIndexed(indices, streams.indices(), 0, draw->instanceCount, draw->firstInstance);
	}
}

}  // namespace bird::metal
