#include "GLFoliageRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "../../foliage/FoliageInteractor.h"
#include "../../foliage/FoliageMaterial.h"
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
#include "GLMesh.h"
#include "GLShader.h"

namespace bird::gl {

namespace {

constexpr uint32_t kInstanceStride = sizeof(FoliageInstanceGpu);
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
	builder.generateMipMaps().filterLinear().clampToEdge();
	if (srgb) builder.srgb();
	return builder.build();
}

uint32_t indexCount(Mesh& mesh) {
	auto* indices = mesh.getIndexBuffer();
	return indices ? static_cast<uint32_t>(indices->getBufferSize()) : 0u;
}

float canopyRadius(const FoliagePrototype& prototype) {
	const AABB& bounds = prototype.getLocalBounds();
	if (bounds.isEmpty()) return 1.0f;
	return std::max(std::max(std::abs(bounds.min.x), std::abs(bounds.max.x)),
			std::max(std::abs(bounds.min.z), std::abs(bounds.max.z)));
}

}  // namespace

GLFoliageRenderer::GLFoliageRenderer(ResourceManager& resources) : m_resources(resources) {
	auto initial = std::make_unique<WindUBOData[]>(1);
	m_windBlock = BufferBuilder<WindUBOData>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
						  .data(std::move(initial), 1)
						  .bindingPoint(UBO_BINDING_WIND)
						  .build();
	m_impostorQuad = buildImpostorQuad();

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
			if (prototype.vbo != 0) glDeleteBuffers(1, &prototype.vbo);
		}
	}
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
		if (prototype.vbo != 0) glDeleteBuffers(1, &prototype.vbo);
	}
	m_systems.erase(found);
}

GLShader& GLFoliageRenderer::program(const std::string& vertex, const std::string& fragment) {
	const auto key = std::make_pair(vertex, fragment);
	auto found = m_programs.find(key);
	if (found == m_programs.end()) {
		found = m_programs.emplace(key, m_resources.loadShader(vertex, fragment)).first;
	}
	return static_cast<GLShader&>(*found->second);
}

GLShader& GLFoliageRenderer::colorProgram(const FoliagePrototype& prototype, Material* material) {
	if (auto* foliageMaterial = dynamic_cast<FoliageMaterial*>(material)) {
		return program(
				foliageMaterial->getVertexShaderPath(), foliageMaterial->getFragmentShaderPath());
	}
	return program(prototype.getVertexShader(), FoliageMaterial::kDefaultFragmentShader);
}

GLShader& GLFoliageRenderer::shadowProgram(const FoliagePrototype& prototype, Material* material) {
	if (auto* foliageMaterial = dynamic_cast<FoliageMaterial*>(material)) {
		return program(foliageMaterial->getVertexShaderPath(), kShadowFragment);
	}
	return program(prototype.getVertexShader(), kShadowFragment);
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

void GLFoliageRenderer::bindInstanceStream(uint32_t vbo, uint32_t firstInstance) {
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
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

void GLFoliageRenderer::syncSystem(FoliageSystem& system, SystemGpu& gpu) {
	const uint32_t count = system.getPrototypeCount();
	if (gpu.prototypes.size() > count) {
		for (size_t i = count; i < gpu.prototypes.size(); i++) {
			if (gpu.prototypes[i].vbo != 0) glDeleteBuffers(1, &gpu.prototypes[i].vbo);
		}
	}
	gpu.prototypes.resize(count);
	gpu.impostorReady.assign(count, false);
	for (uint32_t id = 0; id < count; id++) {
		PrototypeGpu& entry = gpu.prototypes[id];
		FoliagePrototype* prototype = system.prototypeOrNull(id);
		entry.prototype = prototype;
		if (prototype == nullptr) continue;
		if (entry.vbo == 0) glGenBuffers(1, &entry.vbo);
		const std::vector<FoliageInstanceGpu>& instances = system.gpuInstances(id);
		const uint64_t revision = system.gpuRevision(id);
		if (revision != entry.uploadedRevision) {
			glBindBuffer(GL_ARRAY_BUFFER, entry.vbo);
			glBufferData(GL_ARRAY_BUFFER,
					static_cast<GLsizeiptr>(
							std::max<size_t>(instances.size(), 1) * kInstanceStride),
					instances.empty() ? nullptr : instances.data(), GL_STATIC_DRAW);
			glBindBuffer(GL_ARRAY_BUFFER, 0);
			entry.uploadedRevision = revision;
		}
	}
}

void GLFoliageRenderer::prepareFrame(const std::vector<FoliageSystem*>& systems,
		const FoliageFrameInfo& frame, const WorldEnvironment& environment, GLRenderState& state,
		CullingStats& stats) {
	m_frame = frame;
	m_impostorBakesThisFrame = 0;
	m_indirectCursor = 0;
	for (auto& [system, gpu] : m_systems) {
		(void)system;
		gpu.cameraDraws.clear();
	}
	if (systems.empty()) {
		m_trampleActive = false;
		return;
	}
	for (FoliageSystem* system : systems) {
		SystemGpu& gpu = m_systems[system];
		syncSystem(*system, gpu);
		for (uint32_t id = 0; id < gpu.prototypes.size(); id++) {
			if (FoliagePrototype* prototype = system->prototypeOrNull(id)) {
				gpu.impostorReady[id] = ensureImpostor(*prototype, state);
			}
		}
		gpu.cameraDraws.clear();
		FoliageView view;
		view.frustum = frame.frustum;
		view.cameraPosition = frame.cameraPosition;
		view.projectionScale = frame.projectionScale;
		view.shadow = false;
		system->buildDrawList(view, gpu.impostorReady, gpu.cameraDraws, &stats);
	}

	// Trample region: the first system that enables it decides its extent.
	const FoliageSystem* trampler = nullptr;
	for (FoliageSystem* system : systems) {
		if (system->isTrampleEnabled()) {
			trampler = system;
			break;
		}
	}
	m_trampleActive = trampler != nullptr;
	Vector2 previousMin = m_trampleMin;
	const float previousExtent = m_trampleExtent;
	if (m_trampleActive) {
		m_trampleExtent = trampler->getTrampleExtent();
		const float texel = m_trampleExtent / static_cast<float>(kTrampleResolution);
		m_trampleMin = Vector2(
				std::floor((frame.cameraPosition.x - 0.5f * m_trampleExtent) / texel) * texel,
				std::floor((frame.cameraPosition.z - 0.5f * m_trampleExtent) / texel) * texel);
		if (previousExtent != m_trampleExtent) m_trampleValid = false;
	} else {
		m_trampleValid = false;
	}

	uploadWind(environment, frame, systems);

	if (m_trampleActive) {
		ensureTrampleTargets();
		const uint32_t previous = m_trampleCurrent;
		const uint32_t next = 1u - previous;
		TramplePushConstants push{};
		const float recovery = trampler->getTrampleRecoveryTime();
		push.region = Vector4(m_trampleMin.x, m_trampleMin.y, m_trampleExtent,
				std::exp(-std::max(frame.deltaSeconds, 0.0f) / recovery));
		const Vector2 shift = m_trampleValid ? (m_trampleMin - previousMin) / m_trampleExtent
											 : Vector2(4.0f);  // outside: start empty
		push.shift = Vector4(shift, 0.0f, 0.0f);
		glBindFramebuffer(GL_FRAMEBUFFER, m_trampleFramebuffers[next]);
		glViewport(0, 0, kTrampleResolution, kTrampleResolution);
		state.setBlend(GLBlend::None);
		state.setDepthTest(false);
		state.setDepthWrite(false);
		state.setCull(GLCull::None);
		GLShader& update = program(kTrampleVertex, kTrampleFragment);
		update.bind();
		update.setPushConstants(&push, sizeof(push));
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, m_trampleTextures[previous]);
		drawFullscreenQuad();
		m_trampleCurrent = next;
		m_trampleValid = true;
	}

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, static_cast<GLsizei>(frame.targetWidth),
			static_cast<GLsizei>(frame.targetHeight));
	state.invalidate();
}

void GLFoliageRenderer::uploadWind(const WorldEnvironment& environment,
		const FoliageFrameInfo& frame, const std::vector<FoliageSystem*>& systems) {
	(void)systems;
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
		const Vector3 center = interactor->getWorldCenter();
		nearest.emplace_back(glm::length(center - frame.cameraPosition), interactor);
	}
	std::sort(nearest.begin(), nearest.end(),
			[](const auto& a, const auto& b) { return a.first < b.first; });
	const uint32_t count =
			static_cast<uint32_t>(std::min<size_t>(nearest.size(), WIND_MAX_INTERACTORS));
	for (uint32_t i = 0; i < count; i++) {
		FoliageInteractor* interactor = nearest[i].second;
		wind.interactors[i] = Vector4(interactor->getWorldCenter(), interactor->getRadius());
		wind.interactorStrength[i / 4][i % 4] = interactor->getStrength();
	}
	wind.interactorInfo = Vector4(static_cast<float>(count), 0.0f, 0.0f, 0.0f);
	m_windBlock->update(&wind, 1, 0);
	m_windBlock->bindToBindingPoint();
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
	glBindTexture(GL_TEXTURE_2D, m_trampleActive && m_trampleValid
										 ? m_trampleTextures[m_trampleCurrent]
										 : m_trampleDummy);
	glActiveTexture(GL_TEXTURE0);
}

// ----------------------------------------------------------- impostors

bool GLFoliageRenderer::ensureImpostor(FoliagePrototype& prototype, GLRenderState& state) {
	const FoliageImpostorMode mode = prototype.getImpostorMode();
	if (mode == FoliageImpostorMode::None) return false;
	std::shared_ptr<ImpostorAtlas> atlas = prototype._impostorAtlas();
	if (!atlas) {
		const std::string& model = prototype.getLodPath(0);
		if (!model.empty()) {
			if (auto cached = impostor::readFile(
						impostor::cachePath(model, mode, prototype.getImpostorFrameSize()))) {
				if (cached->mode == mode && cached->frameSize == prototype.getImpostorFrameSize()) {
					atlas = std::make_shared<ImpostorAtlas>(std::move(*cached));
					prototype._setImpostorAtlas(atlas);
				}
			}
		}
		if (!atlas) {
			// One bake per frame bounds the hitch when many prototypes appear.
			if (m_impostorBakesThisFrame > 0) return false;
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
	if (!atlas->albedoTexture) {
		atlas->albedoTexture = atlasTexture(atlas->albedo, atlas->atlasSize(), true);
		atlas->normalTexture = atlasTexture(atlas->normal, atlas->atlasSize(), false);
	}
	return true;
}

void GLFoliageRenderer::bakeImpostor(FoliagePrototype& prototype, GLRenderState& state) {
	const FoliageImpostorMode mode = prototype.getImpostorMode();
	const uint32_t frames = impostor::framesPerSide(mode);
	const uint32_t frameSize = prototype.getImpostorFrameSize();
	const uint32_t size = frames * frameSize;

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

	const Vector3 center = prototype.getLocalBounds().isEmpty()
								   ? Vector3(0.0f)
								   : prototype.getLocalBounds().center();
	const float radius = prototype.getBoundingRadius() * 1.02f;
	GLShader& bake = program(kBakeVertex, kBakeFragment);
	const auto& meshes = prototype.getLodMeshes(0);
	for (uint32_t y = 0; y < frames; y++) {
		for (uint32_t x = 0; x < frames; x++) {
			const Vector3 direction = impostor::frameDirection(mode, x, y);
			const Vector3 up =
					(mode == FoliageImpostorMode::Octahedral && std::abs(direction.y) > 0.99f)
							? Vector3(0.0f, 0.0f, -1.0f)
							: Vector3(0.0f, 1.0f, 0.0f);
			const Matrix4 view = glm::lookAt(center + direction * (radius * 3.0f), center, up);
			const Matrix4 projection =
					glm::ortho(-radius, radius, -radius, radius, 0.01f, radius * 6.0f);
			ImpostorBakePushConstants push{projection * view, Vector4(0.0f)};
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

	auto atlas = std::make_shared<ImpostorAtlas>();
	atlas->mode = mode;
	atlas->framesPerSide = frames;
	atlas->frameSize = frameSize;
	atlas->center = center;
	atlas->radius = radius;
	atlas->albedo.resize(static_cast<size_t>(size) * size * 4);
	atlas->normal.resize(atlas->albedo.size());
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, atlas->albedo.data());
	glReadBuffer(GL_COLOR_ATTACHMENT1);
	glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, atlas->normal.data());
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	cleanup();
	m_impostorBakesThisFrame++;

#ifndef NDEBUG
	// Debug builds cache the bake beside the model; release builds only read.
	const std::string& model = prototype.getLodPath(0);
	if (!model.empty()) {
		try {
			impostor::writeFile(impostor::cachePath(model, mode, frameSize), *atlas);
		} catch (const std::exception& error) {
			platform::log(platform::LogLevel::Warning,
					std::string("Foliage impostor cache not written: ") + error.what());
		}
	}
#endif
	prototype._setImpostorAtlas(std::move(atlas));
}

// ---------------------------------------------------------------- draws

void GLFoliageRenderer::planJobs(
		SystemGpu& gpu, const std::vector<FoliageDrawBatch>& batches, bool indirect) {
	m_jobs.clear();
	m_commands.clear();
	auto addJob = [&](const FoliageDrawBatch& batch, int32_t subMesh, uint32_t indexCount) {
		DrawJob job;
		job.batch = batch;
		job.subMesh = subMesh;
		job.indexCount = indexCount;
		job.firstCommand = static_cast<uint32_t>(m_commands.size());
		if (indirect) {
			for (uint32_t i = batch.first; i < batch.first + batch.count; i++) {
				IndirectDrawCommand command;
				command.count = indexCount;
				command.instanceCount = m_batched[i].instanceCount;
				command.baseInstance = m_batched[i].firstInstance;
				m_commands.push_back(command);
			}
		}
		m_jobs.push_back(job);
	};
	for (const FoliageDrawBatch& batch : batches) {
		const FoliageDraw& head = m_batched[batch.first];
		if (head.prototype >= gpu.prototypes.size()) continue;
		const PrototypeGpu& entry = gpu.prototypes[head.prototype];
		const FoliagePrototype* prototype = entry.prototype;
		if (prototype == nullptr || entry.vbo == 0) continue;
		if (head.lod == FOLIAGE_IMPOSTOR_LOD) {
			const auto& atlas = prototype->_impostorAtlas();
			if (atlas && atlas->albedoTexture) addJob(batch, -1, 6);
			continue;
		}
		const auto& meshes = prototype->getLodMeshes(head.lod);
		for (uint32_t s = 0; s < meshes.size(); s++) {
			if (prototype->materialFor(head.lod, s) == nullptr) continue;
			const uint32_t indices = indexCount(*meshes[s]);
			if (indices != 0) addJob(batch, static_cast<int32_t>(s), indices);
		}
	}
	if (indirect && !m_commands.empty()) uploadCommands();
}

void GLFoliageRenderer::uploadCommands() {
	const size_t bytes = m_commands.size() * sizeof(IndirectDrawCommand);
	if (m_indirectBuffer == 0) glGenBuffers(1, &m_indirectBuffer);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, m_indirectBuffer);
	// The camera and every shadow view append their commands to one buffer,
	// which is orphaned (reallocated) once per frame, or when it must grow, so
	// a write never waits on draws still reading earlier commands.
	const bool grow = m_indirectCursor + bytes > m_indirectCapacity;
	if (grow) {
		m_indirectCapacity = std::max({m_indirectCapacity * 2, bytes * 4, size_t(64 * 1024)});
	}
	if (grow || m_indirectCursor == 0) {
		glBufferData(GL_DRAW_INDIRECT_BUFFER, static_cast<GLsizeiptr>(m_indirectCapacity),
				nullptr, GL_STREAM_DRAW);
		m_indirectCursor = 0;
	}
	glBufferSubData(GL_DRAW_INDIRECT_BUFFER, static_cast<GLintptr>(m_indirectCursor),
			static_cast<GLsizeiptr>(bytes), m_commands.data());
	m_indirectListBase = m_indirectCursor;
	m_indirectCursor += bytes;
}

void GLFoliageRenderer::drawJob(const PrototypeGpu& entry, const DrawJob& job, bool indirect) {
	if (indirect) {
		// Instance attributes start at the buffer's origin; each command's
		// base instance selects its chunk.
		bindInstanceStream(entry.vbo, 0);
		glBindBuffer(GL_DRAW_INDIRECT_BUFFER, m_indirectBuffer);
		multiDrawTrianglesIndirect(
				m_indirectListBase + job.firstCommand * sizeof(IndirectDrawCommand),
				job.batch.count);
		uint64_t instances = 0;
		for (uint32_t i = job.batch.first; i < job.batch.first + job.batch.count; i++) {
			instances += m_batched[i].instanceCount;
		}
		frame_stats::recordDraw(static_cast<uint64_t>(job.indexCount / 3) * instances);
		return;
	}
	for (uint32_t i = job.batch.first; i < job.batch.first + job.batch.count; i++) {
		const FoliageDraw& draw = m_batched[i];
		bindInstanceStream(entry.vbo, draw.firstInstance);
		glDrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(job.indexCount),
				GL_UNSIGNED_INT, nullptr, static_cast<GLsizei>(draw.instanceCount));
		frame_stats::recordDraw(static_cast<uint64_t>(job.indexCount / 3) * draw.instanceCount);
	}
}

void GLFoliageRenderer::drawList(FoliageSystem& system, SystemGpu& gpu,
		const std::vector<FoliageDraw>& draws, const Matrix4& viewProjection, bool shadow,
		GLRenderState& state) {
	(void)system;
	if (draws.empty()) return;
	// Chunks sharing prototype, level and band share every piece of state but
	// their instance range, so state is bound once per batch and sub-mesh.
	m_batched.assign(draws.begin(), draws.end());
	const std::vector<FoliageDrawBatch> batches = foliage::batchDraws(m_batched);
	const bool indirect = GLCapabilities::current().multiDrawIndirect;
	planJobs(gpu, batches, indirect);
	if (m_jobs.empty()) return;

	bindTrampleForSampling();
	FoliagePushConstants push{};
	push.viewProjection = viewProjection;
	for (const DrawJob& job : m_jobs) {
		const FoliageDraw& head = m_batched[job.batch.first];
		const PrototypeGpu& entry = gpu.prototypes[head.prototype];
		const FoliagePrototype* prototype = entry.prototype;
		push.lodBand = Vector4(head.bandNear, head.bandFar, prototype->getCrossfadeWidth(),
				prototype->getTranslucency());
		push.density = Vector4(prototype->getDensityStart(), prototype->getDensityEnd(),
				prototype->getDensityFloor(), prototype->getDensityFadeWidth());

		if (job.subMesh < 0) {
			const auto& atlas = prototype->_impostorAtlas();
			const float frames = static_cast<float>(atlas->framesPerSide);
			push.prototypeParams =
					Vector4(atlas->mode == FoliageImpostorMode::Octahedral ? -frames : frames,
							atlas->center.x, atlas->center.y, atlas->center.z);
			push.cameraPosition = Vector4(m_frame.cameraPosition, atlas->radius);
			GLShader& impostorProgram = program(kImpostorVertex, kImpostorFragment);
			impostorProgram.bind();
			impostorProgram.setPushConstants(&push, sizeof(push));
			bindTextureUnit(0, *atlas->albedoTexture);
			bindTextureUnit(1, *atlas->normalTexture);
			state.setCull(GLCull::None);
			glBindVertexArray(vaoFor(m_impostorQuad));
			drawJob(entry, job, indirect);
			continue;
		}

		push.prototypeParams = Vector4(prototype->getHeight(), prototype->getSwayAmplitude(),
				canopyRadius(*prototype), prototype->getInteractionStrength());
		push.cameraPosition = Vector4(m_frame.cameraPosition, 0.0f);
		const uint32_t s = static_cast<uint32_t>(job.subMesh);
		Material* material = prototype->materialFor(head.lod, s);
		GLShader& shader =
				shadow ? shadowProgram(*prototype, material) : colorProgram(*prototype, material);
		shader.bind();
		bindMaterial(*material, state);
		shader.setPushConstants(&push, sizeof(push));
		glBindVertexArray(vaoFor(prototype->getLodMeshes(head.lod)[s]));
		drawJob(entry, job, indirect);
	}
	glBindVertexArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	if (indirect) glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
}

void GLFoliageRenderer::drawGBuffer(GLRenderState& state) {
	for (auto& [system, gpu] : m_systems) {
		drawList(*system, gpu, gpu.cameraDraws, m_frame.viewProjection, false, state);
	}
}

void GLFoliageRenderer::drawShadowView(const ShadowView& view, GLRenderState& state) {
	for (auto& [system, gpu] : m_systems) {
		m_scratch.clear();
		FoliageView foliageView;
		foliageView.frustum = view.frustum;
		foliageView.cameraPosition = m_frame.cameraPosition;
		foliageView.projectionScale = m_frame.projectionScale;
		foliageView.shadow = true;
		system->buildDrawList(foliageView, gpu.impostorReady, m_scratch, nullptr);
		drawList(*system, gpu, m_scratch, view.viewProjection, true, state);
	}
}

}  // namespace bird::gl
