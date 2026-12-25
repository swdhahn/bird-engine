#include "GLFoliageRenderer.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

#include "../../diagnostics/Profiler.h"
#include "../../foliage/FoliagePrototype.h"
#include "../../foliage/FoliageSystem.h"
#include "../../foliage/ImpostorAtlas.h"
#include "../../platform/Log.h"
#include "../../scene/Camera.h"
#include "../../util/ResourceManager.h"
#include "../generic/FrameStats.h"
#include "../generic/Material.h"
#include "../generic/Mesh.h"
#include "../generic/Texture.h"
#include "GLApi.h"
#include "GLCapabilities.h"
#include "GLDrawCommands.h"
#include "GLFoliageCuller.h"
#include "GLMesh.h"
#include "GLShader.h"

namespace bird::gl {

namespace {

constexpr uint32_t kInstanceStride = sizeof(FoliageInstanceGpu);
constexpr uint32_t kTrampleResolution = foliage::TrampleRegion::kResolution;
const foliage::ShaderPaths kBakeShaders = {
		"assets/shaders/impostor_bake.vert", "assets/shaders/impostor_bake.frag"};
const foliage::ShaderPaths kTrampleShaders = {
		"assets/shaders/passthrough.vert", "assets/shaders/foliage_trample.frag"};

}  // namespace

GLFoliageRenderer::GLFoliageRenderer(ResourceManager& resources) : m_resources(resources) {
	if (GLCapabilities::current().gpuCulling) m_culler = std::make_unique<GLFoliageCuller>();
	auto initial = std::make_unique<WindUBOData[]>(1);
	m_windBlock = BufferBuilder<WindUBOData>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
						  .data(std::move(initial), 1)
						  .bindingPoint(UBO_BINDING_WIND)
						  .build();
	m_impostorQuad = foliage::buildImpostorQuad();

	// Sampled when the trample map is off: a flat, untouched texel.
	const uint8_t rest[4] = {128, 128, 0, 255};
	glGenTextures(1, &m_trampleDummy);
	glBindTexture(GL_TEXTURE_2D, m_trampleDummy);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, rest);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glBindTexture(GL_TEXTURE_2D, 0);
}

GLFoliageRenderer::~GLFoliageRenderer() {
	for (auto& [system, gpu] : m_systems) {
		(void)system;
		for (PrototypeGpu& prototype : gpu.prototypes) {
			recycleBuffer(prototype);
		}
	}
	for (const FreeBuffer& buffer : m_freeBuffers) glDeleteBuffers(1, &buffer.vbo);
	for (auto& [mesh, entry] : m_vaos) {
		(void)mesh;
		glDeleteVertexArrays(1, &entry.vao);
	}
	glDeleteTextures(2, m_trampleTextures);
	glDeleteFramebuffers(2, m_trampleFramebuffers);
	if (m_indirectBuffer != 0) glDeleteBuffers(1, &m_indirectBuffer);
	glDeleteTextures(1, &m_trampleDummy);
}

void GLFoliageRenderer::release(FoliageSystem* system) {
	auto found = m_systems.find(system);
	if (found == m_systems.end()) return;
	for (PrototypeGpu& prototype : found->second.prototypes) {
		recycleBuffer(prototype);
	}
	m_systems.erase(found);
}

GLShader& GLFoliageRenderer::program(const foliage::ShaderPaths& paths) {
	auto found = m_programs.find(paths);
	if (found == m_programs.end()) {
		found = m_programs.emplace(paths, m_resources.loadShader(paths.vertex, paths.fragment))
						.first;
	}
	return static_cast<GLShader&>(*found->second);
}

uint32_t GLFoliageRenderer::vaoFor(const std::shared_ptr<Mesh>& mesh) {
	VaoEntry& entry = m_vaos[mesh.get()];
	if (entry.vao != 0 && entry.mesh.lock() == mesh) return entry.vao;
	if (entry.vao != 0) glDeleteVertexArrays(1, &entry.vao);
	entry.mesh = mesh;
	entry.vao = static_cast<GLMesh&>(*mesh).createVertexArrayCopy();
	glBindVertexArray(entry.vao);
	for (uint32_t location = GLMesh::ATTRIBUTE_FIRST_INSTANCE;
			location < GLMesh::ATTRIBUTE_FIRST_INSTANCE + 4; location++) {
		glEnableVertexAttribArray(location);
		glVertexAttribDivisor(location, 1);
	}
	glBindVertexArray(0);
	return entry.vao;
}

void GLFoliageRenderer::setInstanceStream(uint32_t firstInstance) {
	const uintptr_t base = static_cast<uintptr_t>(firstInstance) * kInstanceStride;
	const GLuint first = GLMesh::ATTRIBUTE_FIRST_INSTANCE;
	glVertexAttribPointer(first + 0, 3, GL_FLOAT, GL_FALSE, kInstanceStride,
			reinterpret_cast<const void*>(base + offsetof(FoliageInstanceGpu, position)));
	glVertexAttribPointer(first + 1, 4, GL_SHORT, GL_TRUE, kInstanceStride,
			reinterpret_cast<const void*>(base + offsetof(FoliageInstanceGpu, rotation)));
	glVertexAttribPointer(first + 2, 2, GL_HALF_FLOAT, GL_FALSE, kInstanceStride,
			reinterpret_cast<const void*>(base + offsetof(FoliageInstanceGpu, scaleRank)));
	glVertexAttribPointer(first + 3, 4, GL_UNSIGNED_BYTE, GL_TRUE, kInstanceStride,
			reinterpret_cast<const void*>(base + offsetof(FoliageInstanceGpu, variation)));
}

// --------------------------------------------------------------- frame

void GLFoliageRenderer::recycleBuffer(PrototypeGpu& entry) {
	if (entry.vbo != 0) m_freeBuffers.push_back({entry.vbo, entry.capacity});
	entry.vbo = 0;
	entry.capacity = 0;
	if (m_freeBuffers.size() > kMaxFreeBuffers) {
		glDeleteBuffers(1, &m_freeBuffers.front().vbo);
		m_freeBuffers.erase(m_freeBuffers.begin());
	}
}

void GLFoliageRenderer::acquireBuffer(PrototypeGpu& entry, uint32_t records) {
	// Drivers stall for many milliseconds when megabytes are allocated and
	// freed as cells stream, so cells inherit the buffers of unloaded ones.
	auto best = m_freeBuffers.end();
	for (auto it = m_freeBuffers.begin(); it != m_freeBuffers.end(); ++it) {
		if (it->capacity < records || it->capacity / 2 > std::max(records, kBufferGranularity)) {
			continue;
		}
		if (best == m_freeBuffers.end() || it->capacity < best->capacity) best = it;
	}
	if (best != m_freeBuffers.end()) {
		entry.vbo = best->vbo;
		entry.capacity = best->capacity;
		m_freeBuffers.erase(best);
		return;
	}
	entry.capacity = (records / kBufferGranularity + 1) * kBufferGranularity;
	glGenBuffers(1, &entry.vbo);
	glBindBuffer(GL_ARRAY_BUFFER, entry.vbo);
	glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(entry.capacity) * kInstanceStride,
			nullptr, GL_STATIC_DRAW);
}

void GLFoliageRenderer::uploadInstances(FoliageSystem& system, uint32_t id, PrototypeGpu& entry) {
	const uint32_t needed = system.gpuCapacity(id);
	const uint64_t layer = system.layerIdentity(id);
	if (needed == 0) {
		recycleBuffer(entry);
		return;
	}
	const bool replace = entry.vbo == 0 || needed > entry.capacity || layer != entry.layer;
	if (replace) {
		const bool growing = entry.vbo != 0 && layer == entry.layer && entry.capacity > 0;
		// Grow geometrically, so steady edits rarely reallocate.
		const uint32_t wanted =
				growing ? std::max(needed, entry.capacity + entry.capacity / 2) : needed;
		recycleBuffer(entry);
		acquireBuffer(entry, wanted);
		entry.layer = layer;
		system.queueAllUploads(id);
		// Contents already on screen must not disappear while the buffer grows.
		entry.ready = growing;
	}
	glBindBuffer(GL_ARRAY_BUFFER, entry.vbo);
	uint32_t unlimited = std::numeric_limits<uint32_t>::max();
	const bool finished = system.flushGpuChanges(
			id,
			[](uint32_t offset, const FoliageInstanceGpu* records, uint32_t count) {
				glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(offset) * kInstanceStride,
						static_cast<GLsizeiptr>(count) * kInstanceStride, records);
				frame_stats::recordUpload(static_cast<uint64_t>(count) * kInstanceStride);
			},
			entry.ready ? unlimited : m_uploadBudget);
	entry.ready = entry.ready || finished;
	glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void GLFoliageRenderer::syncSystem(FoliageSystem& system, SystemGpu& gpu) {
	PROFILE_SCOPE("FoliageUpload");
	const uint32_t count = system.getPrototypeCount();
	if (gpu.prototypes.size() > count) {
		for (size_t i = count; i < gpu.prototypes.size(); i++) {
			recycleBuffer(gpu.prototypes[i]);
		}
	}
	gpu.prototypes.resize(count);
	gpu.impostorReady.assign(count, false);
	for (uint32_t id = 0; id < count; id++) {
		PrototypeGpu& entry = gpu.prototypes[id];
		FoliagePrototype* prototype = system.prototypeOrNull(id);
		entry.prototype = prototype;
		if (prototype != nullptr) uploadInstances(system, id, entry);
	}
}

void GLFoliageRenderer::prepareFrame(const std::vector<FoliageSystem*>& systems,
		const FoliageFrameInfo& frame, const WorldEnvironment& environment, GLRenderState& state,
		CullingStats& stats) {
	m_frame = frame;
	if (m_culler) m_culler->beginFrame();
	m_impostorBakesThisFrame = 0;
	m_uploadBudget = kUploadsPerFrame;
	m_indirectCursor = 0;
	for (auto& [system, gpu] : m_systems) {
		(void)system;
		gpu.cameraDraws.clear();
	}
	if (systems.empty()) {
		m_trample.advance(systems, frame);
		return;
	}
	bool createdBuffers = false;
	for (FoliageSystem* system : systems) {
		// A system's first upload can be megabytes: spread them over frames.
		if (m_systems.find(system) == m_systems.end()) {
			if (createdBuffers) continue;
			createdBuffers = true;
		}
		SystemGpu& gpu = m_systems[system];
		syncSystem(*system, gpu);
		for (uint32_t id = 0; id < gpu.prototypes.size(); id++) {
			if (FoliagePrototype* prototype = system->prototypeOrNull(id)) {
				gpu.impostorReady[id] = ensureImpostor(*prototype, state);
			}
		}
		gpu.cameraDraws.clear();
		gpu.offset = Vector3(system->getOrigin() - frame.renderOrigin);
		system->buildDrawList(
				foliage::cameraView(frame), gpu.impostorReady, gpu.cameraDraws, &stats);
	}

	const bool updateMap = m_trample.advance(systems, frame);
	WindUBOData wind = foliage::buildWindBlock(environment, frame, m_trample);
	m_windBlock->update(&wind, 1, 0);
	m_windBlock->bindToBindingPoint();
	if (updateMap) updateTrample(state);

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, static_cast<GLsizei>(frame.targetWidth),
			static_cast<GLsizei>(frame.targetHeight));
	state.invalidate();
}

void GLFoliageRenderer::updateTrample(GLRenderState& state) {
	ensureTrampleTargets();
	const uint32_t previous = m_trampleCurrent;
	m_trampleCurrent = 1u - previous;
	glBindFramebuffer(GL_FRAMEBUFFER, m_trampleFramebuffers[m_trampleCurrent]);
	glViewport(0, 0, kTrampleResolution, kTrampleResolution);
	state.setBlend(GLBlend::None);
	state.setDepthTest(false);
	state.setDepthWrite(false);
	state.setCull(GLCull::None);
	GLShader& update = program(kTrampleShaders);
	update.bind();
	update.setPushConstants(&m_trample.updateConstants(), sizeof(TramplePushConstants));
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, m_trampleTextures[previous]);
	drawFullscreenQuad();
}

void GLFoliageRenderer::ensureTrampleTargets() {
	if (m_trampleTextures[0] != 0) return;
	std::vector<uint8_t> rest(kTrampleResolution * kTrampleResolution * 4);
	for (size_t i = 0; i < rest.size(); i += 4) {
		rest[i] = 128;
		rest[i + 1] = 128;
		rest[i + 2] = 0;
		rest[i + 3] = 255;
	}
	glGenTextures(2, m_trampleTextures);
	glGenFramebuffers(2, m_trampleFramebuffers);
	for (int i = 0; i < 2; i++) {
		glBindTexture(GL_TEXTURE_2D, m_trampleTextures[i]);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kTrampleResolution, kTrampleResolution, 0, GL_RGBA,
				GL_UNSIGNED_BYTE, rest.data());
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glBindFramebuffer(GL_FRAMEBUFFER, m_trampleFramebuffers[i]);
		glFramebufferTexture2D(
				GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_trampleTextures[i], 0);
		const GLenum buffers[1] = {GL_COLOR_ATTACHMENT0};
		glDrawBuffers(1, buffers);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
			throw std::runtime_error("GLFoliageRenderer: trample framebuffer is incomplete");
		}
	}
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void GLFoliageRenderer::bindTrampleForSampling() {
	glActiveTexture(GL_TEXTURE0 + SAMPLER_BINDING_TRAMPLE);
	glBindTexture(GL_TEXTURE_2D,
			m_trample.isActive() ? m_trampleTextures[m_trampleCurrent] : m_trampleDummy);
	glActiveTexture(GL_TEXTURE0);
}

// ----------------------------------------------------------- impostors

bool GLFoliageRenderer::ensureImpostor(FoliagePrototype& prototype, GLRenderState& state) {
	const FoliageImpostorMode mode = prototype.getImpostorMode();
	if (mode == FoliageImpostorMode::None) return false;
	std::shared_ptr<ImpostorAtlas> atlas = prototype._impostorAtlas();
	if (!atlas) {
		// One bake per frame bounds the hitch when many prototypes appear. The
		// others wait before the cache lookup, which would read files each frame.
		if (m_impostorBakesThisFrame > 0) return false;
		atlas = impostor::readCached(prototype);
		if (atlas) prototype._setImpostorAtlas(atlas);
		if (!atlas) {
			try {
				bakeImpostor(prototype, state);
			} catch (const std::exception& error) {
				platform::log(platform::LogLevel::Error,
						std::string("Foliage impostor bake failed: ") + error.what());
				prototype.setImpostorMode(FoliageImpostorMode::None);
				return false;
			}
			atlas = prototype._impostorAtlas();
			if (!atlas) return false;
		}
	}
	impostor::createTextures(*atlas);
	return true;
}

void GLFoliageRenderer::bakeImpostor(FoliagePrototype& prototype, GLRenderState& state) {
	const std::shared_ptr<ImpostorAtlas> atlas = impostor::createAtlas(prototype);
	const uint32_t frames = atlas->framesPerSide;
	const uint32_t frameSize = atlas->frameSize;
	const uint32_t size = atlas->atlasSize();

	GLuint textures[2] = {0, 0};
	GLuint depth = 0;
	GLuint framebuffer = 0;
	glGenTextures(2, textures);
	for (GLuint texture : textures) {
		glBindTexture(GL_TEXTURE_2D, texture);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	}
	glBindTexture(GL_TEXTURE_2D, 0);
	glGenRenderbuffers(1, &depth);
	glBindRenderbuffer(GL_RENDERBUFFER, depth);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, size, size);
	glGenFramebuffers(1, &framebuffer);
	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[0], 0);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, textures[1], 0);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
	const GLenum buffers[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
	glDrawBuffers(2, buffers);
	auto cleanup = [&]() {
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glDeleteFramebuffers(1, &framebuffer);
		glDeleteRenderbuffers(1, &depth);
		glDeleteTextures(2, textures);
		glBindVertexArray(0);
		state.invalidate();
	};
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		cleanup();
		throw std::runtime_error("impostor bake framebuffer is incomplete");
	}

	glViewport(0, 0, size, size);
	state.setScissor(false);
	state.setBlend(GLBlend::None);
	state.setDepthTest(true);
	state.setDepthWrite(true);
	state.setDepthFunc(GLDepthFunc::Less);
	const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
	glClearBufferfv(GL_COLOR, 0, clear);
	glClearBufferfv(GL_COLOR, 1, clear);
	glClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 0);

	GLShader& bake = program(kBakeShaders);
	const auto& meshes = prototype.getLodMeshes(0);
	for (uint32_t y = 0; y < frames; y++) {
		for (uint32_t x = 0; x < frames; x++) {
			ImpostorBakePushConstants push{
					impostor::frameViewProjection(*atlas, x, y), Vector4(0.0f)};
			glViewport(static_cast<GLint>(x * frameSize), static_cast<GLint>(y * frameSize),
					static_cast<GLsizei>(frameSize), static_cast<GLsizei>(frameSize));
			for (uint32_t s = 0; s < meshes.size(); s++) {
				Material* material = prototype.materialFor(0, s);
				if (material == nullptr) continue;
				bake.bind();
				bindMaterial(*material, state);
				state.setCull(GLCull::None);
				auto* uvs = meshes[s]->getTextureCoordBuffer();
				push.options.x = uvs != nullptr && uvs->getBufferSize() > 0 ? 1.0f : 0.0f;
				bake.setPushConstants(&push, sizeof(push));
				drawMesh(*meshes[s]);
			}
		}
	}

	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, atlas->albedo.data());
	glReadBuffer(GL_COLOR_ATTACHMENT1);
	glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, atlas->normal.data());
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	cleanup();
	m_impostorBakesThisFrame++;

	impostor::writeCached(impostor::cachePath(prototype), *atlas);
	prototype._setImpostorAtlas(atlas);
}

// ---------------------------------------------------------------- draws

void GLFoliageRenderer::collectRuns(SystemGpu& gpu, std::vector<FoliageDraw>& draws) {
	for (const FoliageDrawBatch& batch : foliage::batchDraws(draws)) {
		const FoliageDraw& first = draws[batch.first];
		if (first.prototype >= gpu.prototypes.size()) continue;
		const PrototypeGpu& entry = gpu.prototypes[first.prototype];
		if (entry.prototype != nullptr && entry.vbo != 0 && entry.ready) {
			m_runs.push_back({&gpu, &entry, &first, batch.count});
		}
	}
}

void GLFoliageRenderer::uploadCommands() {
	m_commands.clear();
	for (Run& run : m_runs) {
		run.firstCommand = m_commands.size();
		const auto addDraws = [&](uint32_t indices) {
			for (size_t i = 0; i < run.drawCount; i++) {
				IndirectDrawCommand command;
				command.count = indices;
				command.instanceCount = run.draws[i].instanceCount;
				command.baseInstance = run.draws[i].firstInstance;
				m_commands.push_back(command);
			}
		};
		const FoliagePrototype& prototype = *run.entry->prototype;
		for (const uint32_t indices : foliage::drawnIndexCounts(prototype, run.draws[0].lod)) {
			addDraws(indices);
		}
	}

	const size_t bytes = m_commands.size() * sizeof(IndirectDrawCommand);
	if (m_indirectBuffer == 0) glGenBuffers(1, &m_indirectBuffer);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, m_indirectBuffer);
	// The camera and every shadow view append their commands to one buffer,
	// which is orphaned (reallocated) once per frame, or when it must grow, so
	// a write never waits on draws still reading earlier commands.
	const bool grow = m_indirectCursor + bytes > m_indirectCapacity;
	if (grow) {
		m_indirectCapacity = std::max({m_indirectCapacity * 2, bytes * 4, size_t{64} * 1024});
	}
	if (grow || m_indirectCursor == 0) {
		glBufferData(GL_DRAW_INDIRECT_BUFFER, static_cast<GLsizeiptr>(m_indirectCapacity), nullptr,
				GL_STREAM_DRAW);
		m_indirectCursor = 0;
	}
	glBufferSubData(GL_DRAW_INDIRECT_BUFFER, static_cast<GLintptr>(m_indirectCursor),
			static_cast<GLsizeiptr>(bytes), m_commands.data());
	m_indirectListBase = m_indirectCursor;
	m_indirectCursor += bytes;
}

void GLFoliageRenderer::cullRuns(const Frustum& frustum) {
	m_culler->beginView();
	for (const Run& run : m_runs) {
		const FoliageDraw& first = run.draws[0];
		const FoliagePrototype& prototype = *run.entry->prototype;
		foliage::CullRun cull;
		cull.draws = run.draws;
		cull.drawCount = run.drawCount;
		cull.frustum = frustum;
		cull.cameraPosition = m_frame.cameraPosition;
		cull.systemOrigin = run.system->offset;
		cull.bounds = foliage::cullBounds(prototype, first);
		cull.indexCounts = foliage::drawnIndexCounts(prototype, first.lod);
		m_culler->add(run.entry->vbo, cull);
	}
	m_culler->dispatch();
}

void GLFoliageRenderer::drawRuns(
		const Matrix4& viewProjection, const Frustum& frustum, bool shadow, GLRenderState& state) {
	if (m_runs.empty()) return;
	PROFILE_SCOPE("FoliageSubmit");
	uint64_t instances = 0;
	for (const Run& run : m_runs) {
		for (size_t i = 0; i < run.drawCount; i++) instances += run.draws[i].instanceCount;
	}
	m_gpuCulledView = m_culler && instances >= kMinimumGpuCulledInstances;
	const bool multiDraw = !m_gpuCulledView && GLCapabilities::current().multiDrawIndirect;
	m_commands.clear();
	if (m_gpuCulledView) cullRuns(frustum);
	if (multiDraw) uploadCommands();
	bindTrampleForSampling();
	for (size_t i = 0; i < m_runs.size(); i++) drawRun(i, viewProjection, shadow, state);
	glBindVertexArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	if (m_gpuCulledView || multiDraw) glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
	m_runs.clear();
}

void GLFoliageRenderer::submitRun(
		size_t index, const std::shared_ptr<Mesh>& mesh, uint32_t subMesh, uint32_t indices) {
	const Run& run = m_runs[index];
	glBindVertexArray(vaoFor(mesh));
	const Vector3& origin = run.system->offset;
	uint64_t instances = 0;
	for (size_t i = 0; i < run.drawCount; i++) instances += run.draws[i].instanceCount;
	glVertexAttrib3f(GLMesh::ATTRIBUTE_INSTANCE_ORIGIN, origin.x, origin.y, origin.z);
#ifndef BIRD_GL_ES
	if (m_gpuCulledView) {
		const GLFoliageCuller::Output& output = m_culler->output(index);
		glBindBuffer(GL_ARRAY_BUFFER, m_culler->visibleBuffer());
		setInstanceStream(output.firstVisible);
		glBindBuffer(GL_DRAW_INDIRECT_BUFFER, m_culler->commandBuffer());
		const uintptr_t offset = (uintptr_t{output.firstCommand} + subMesh) *
								 sizeof(IndirectDrawCommand);
		glDrawElementsIndirect(
				GL_TRIANGLES, GL_UNSIGNED_INT, reinterpret_cast<const void*>(offset));
		// The surviving count stays on the GPU; the chunks' total bounds it.
		frame_stats::recordDraw(indices / 3 * instances);
		return;
	}
#endif
	glBindBuffer(GL_ARRAY_BUFFER, run.entry->vbo);
	if (!m_commands.empty()) {
		// Each command's base instance selects its chunk in the stream.
		setInstanceStream(0);
		glBindBuffer(GL_DRAW_INDIRECT_BUFFER, m_indirectBuffer);
		const size_t first = run.firstCommand + subMesh * run.drawCount;
		multiDrawTrianglesIndirect(m_indirectListBase + first * sizeof(IndirectDrawCommand),
				static_cast<uint32_t>(run.drawCount));
		frame_stats::recordDraw(indices / 3 * instances);
		return;
	}
	for (size_t i = 0; i < run.drawCount; i++) {
		const FoliageDraw& draw = run.draws[i];
		setInstanceStream(draw.firstInstance);
		glDrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(indices), GL_UNSIGNED_INT,
				nullptr, static_cast<GLsizei>(draw.instanceCount));
		frame_stats::recordDraw(static_cast<uint64_t>(indices / 3) * draw.instanceCount);
	}
}

void GLFoliageRenderer::drawRun(
		size_t index, const Matrix4& viewProjection, bool shadow, GLRenderState& state) {
	const FoliageDraw& first = m_runs[index].draws[0];
	const FoliagePrototype& prototype = *m_runs[index].entry->prototype;
	if (first.lod == FOLIAGE_IMPOSTOR_LOD) {
		const auto& atlas = prototype._impostorAtlas();
		if (!atlas || !atlas->albedoTexture) return;
		const FoliagePushConstants push = foliage::pushConstants(
				prototype, first, viewProjection, m_frame.cameraPosition);
		GLShader& impostorProgram = program(foliage::impostorShaders());
		impostorProgram.bind();
		impostorProgram.setPushConstants(&push, sizeof(push));
		bindTextureUnit(0, *atlas->albedoTexture);
		bindTextureUnit(1, *atlas->normalTexture);
		state.setCull(GLCull::None);
		submitRun(index, m_impostorQuad, 0, 6);
		return;
	}

	const FoliagePushConstants push =
			foliage::pushConstants(prototype, first, viewProjection, m_frame.cameraPosition);
	const auto& meshes = prototype.getLodMeshes(first.lod);
	for (uint32_t s = 0; s < meshes.size(); s++) {
		Material* material = prototype.materialFor(first.lod, s);
		const uint32_t indices = foliage::indexCount(*meshes[s]);
		if (material == nullptr || indices == 0) continue;
		GLShader& shader = program(foliage::meshShaders(prototype, material, shadow));
		shader.bind();
		bindMaterial(*material, state);
		shader.setPushConstants(&push, sizeof(push));
		submitRun(index, meshes[s], s, indices);
	}
}

void GLFoliageRenderer::drawGBuffer(GLRenderState& state) {
	for (auto& [system, gpu] : m_systems) {
		(void)system;
		collectRuns(gpu, gpu.cameraDraws);
	}
	drawRuns(m_frame.viewProjection, m_frame.frustum, false, state);
}

void GLFoliageRenderer::drawShadowView(const ShadowView& view, GLRenderState& state) {
	const FoliageView foliageView = foliage::shadowView(m_frame, view.frustum);
	for (auto& [system, gpu] : m_systems) {
		gpu.shadowDraws.clear();
		system->buildDrawList(foliageView, gpu.impostorReady, gpu.shadowDraws, nullptr);
		collectRuns(gpu, gpu.shadowDraws);
	}
	drawRuns(view.viewProjection, view.frustum, true, state);
}

}  // namespace bird::gl
