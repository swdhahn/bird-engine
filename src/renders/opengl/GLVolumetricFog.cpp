#include "GLVolumetricFog.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "../../util/ResourceManager.h"
#include "GLApi.h"
#include "GLDrawCommands.h"

namespace bird::gl {

namespace {

/** Share of the new sample once history exists: about twenty frames of memory. */
constexpr float kNewSampleShare = 0.05f;
/** Low-discrepancy step between the depths sampled by successive frames. */
constexpr double kGoldenRatio = 0.61803398874989;

void setSampling(GLenum target) {
	glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	if (target == GL_TEXTURE_3D) {
		glTexParameteri(target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	}
}

/**
 * A framebuffer whose attachments are consecutive slices of a 3D texture,
 * followed by an optional 2D texture at the attachment after `slices`.
 */
uint32_t createTarget(
		uint32_t grid, uint32_t first, uint32_t slices, uint32_t depth, uint32_t carry) {
	uint32_t target = 0;
	glGenFramebuffers(1, &target);
	glBindFramebuffer(GL_FRAMEBUFFER, target);
	std::array<GLenum, 4> buffers{GL_NONE, GL_NONE, GL_NONE, GL_NONE};
	for (uint32_t i = 0; i < slices && first + i < depth; i++) {
		buffers[i] = GL_COLOR_ATTACHMENT0 + i;
		glFramebufferTextureLayer(
				GL_FRAMEBUFFER, buffers[i], grid, 0, static_cast<GLint>(first + i));
	}
	if (carry != 0) {
		buffers[slices] = GL_COLOR_ATTACHMENT0 + slices;
		glFramebufferTexture2D(GL_FRAMEBUFFER, buffers[slices], GL_TEXTURE_2D, carry, 0);
	}
	glDrawBuffers(static_cast<GLsizei>(buffers.size()), buffers.data());
	return target;
}

struct ScatterPushConstants {
	Matrix4 previousViewProjection;
	Vector4 gridSize;
	Vector4 sampling;
};
static_assert(sizeof(ScatterPushConstants) == 96, "push constant drift");

struct IntegratePushConstants {
	Vector4 gridSize;
	Vector4 range;
};
static_assert(sizeof(IntegratePushConstants) == 32, "push constant drift");

}  // namespace

GLVolumetricFog::GLVolumetricFog(ResourceManager& resources) {
	m_scatterShader = resources.loadShader(
			"assets/shaders/passthrough.vert", "assets/shaders/fog_scatter.frag");
	m_integrateShader = resources.loadShader(
			"assets/shaders/passthrough.vert", "assets/shaders/fog_integrate.frag");
	const uint8_t clear[4] = {0, 0, 0, 255};
	glGenTextures(1, &m_empty);
	glBindTexture(GL_TEXTURE_3D, m_empty);
	glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 1, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, clear);
	setSampling(GL_TEXTURE_3D);
	glBindTexture(GL_TEXTURE_3D, 0);
}

GLVolumetricFog::~GLVolumetricFog() {
	release();
	glDeleteTextures(1, &m_empty);
}

void GLVolumetricFog::release() {
	for (auto& targets : m_scatterTargets) {
		glDeleteFramebuffers(static_cast<GLsizei>(targets.size()), targets.data());
		targets.clear();
	}
	glDeleteFramebuffers(
			static_cast<GLsizei>(m_integrateTargets.size()), m_integrateTargets.data());
	m_integrateTargets.clear();
	glDeleteTextures(2, m_scattering.data());
	glDeleteTextures(2, m_carry.data());
	glDeleteTextures(1, &m_integrated);
	m_scattering = {0, 0};
	m_carry = {0, 0};
	m_integrated = 0;
	m_size = {0, 0, 0};
	m_hasHistory = false;
}

uint32_t GLVolumetricFog::createGrid() const {
	uint32_t id = 0;
	glGenTextures(1, &id);
	glBindTexture(GL_TEXTURE_3D, id);
	glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F, static_cast<GLsizei>(m_size.width),
			static_cast<GLsizei>(m_size.height), static_cast<GLsizei>(m_size.depth), 0, GL_RGBA,
			GL_HALF_FLOAT, nullptr);
	setSampling(GL_TEXTURE_3D);
	return id;
}

void GLVolumetricFog::resize(const fog::GridSize& size) {
	if (size == m_size) return;
	release();
	m_size = size;
	glActiveTexture(GL_TEXTURE0);
	for (uint32_t& grid : m_scattering) grid = createGrid();
	m_integrated = createGrid();
	glBindTexture(GL_TEXTURE_3D, 0);
	glGenTextures(2, m_carry.data());
	for (uint32_t carry : m_carry) {
		glBindTexture(GL_TEXTURE_2D, carry);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, static_cast<GLsizei>(size.width),
				static_cast<GLsizei>(size.height), 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
		setSampling(GL_TEXTURE_2D);
	}
	glBindTexture(GL_TEXTURE_2D, 0);

	bool complete = true;
	const auto check = [&complete](uint32_t target) {
		complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
		return target;
	};
	for (uint32_t i = 0; i < m_scattering.size(); i++) {
		for (uint32_t first = 0; first < size.depth; first += kSlicesPerScatter) {
			m_scatterTargets[i].push_back(
					check(createTarget(m_scattering[i], first, kSlicesPerScatter, size.depth, 0)));
		}
	}
	for (uint32_t first = 0; first < size.depth; first += kSlicesPerIntegrate) {
		const uint32_t carry = m_carry[(first / kSlicesPerIntegrate) % 2];
		m_integrateTargets.push_back(
				check(createTarget(m_integrated, first, kSlicesPerIntegrate, size.depth, carry)));
	}
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	if (!complete) {
		release();
		throw std::runtime_error("GLVolumetricFog: cannot render to a 3D RGBA16F texture");
	}
}

void GLVolumetricFog::fill(const Matrix4& viewProjection, const WorldVector3& origin,
		float distance, GLRenderState& state) {
	if (m_integrated == 0) throw std::logic_error("GLVolumetricFog: resize() before fill()");
	state.setDepthTest(false);
	state.setDepthWrite(false);
	state.setBlend(GLBlend::None);
	state.setCull(GLCull::None);
	glViewport(0, 0, static_cast<GLsizei>(m_size.width), static_cast<GLsizei>(m_size.height));

	const bool useHistory = m_hasHistory && distance == m_previousDistance;
	m_current = 1 - m_current;
	m_frame++;
	const Vector4 grid(static_cast<float>(m_size.width), static_cast<float>(m_size.height),
			static_cast<float>(m_size.depth), 0.0f);

	ScatterPushConstants scatter;
	// This frame's coordinates count from another origin than the last one's.
	scatter.previousViewProjection =
			glm::translate(m_previousViewProjection, Vector3(origin - m_previousOrigin));
	scatter.gridSize = grid;
	scatter.sampling = Vector4(static_cast<float>(std::fmod(m_frame * kGoldenRatio, 1.0)),
			useHistory ? kNewSampleShare : 1.0f, 0.0f, 0.0f);
	auto& scatterShader = static_cast<GLShader&>(*m_scatterShader);
	scatterShader.bind();
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_3D, m_scattering[1 - m_current]);
	const auto& scatterTargets = m_scatterTargets[m_current];
	for (size_t i = 0; i < scatterTargets.size(); i++) {
		glBindFramebuffer(GL_FRAMEBUFFER, scatterTargets[i]);
		scatter.gridSize.w = static_cast<float>(i * kSlicesPerScatter);
		scatterShader.setPushConstants(&scatter, sizeof(scatter));
		drawFullscreenQuad();
	}

	IntegratePushConstants integrate{grid, Vector4(distance, 0.0f, 0.0f, 0.0f)};
	auto& integrateShader = static_cast<GLShader&>(*m_integrateShader);
	integrateShader.bind();
	glBindTexture(GL_TEXTURE_3D, m_scattering[m_current]);
	glActiveTexture(GL_TEXTURE1);
	for (size_t i = 0; i < m_integrateTargets.size(); i++) {
		glBindFramebuffer(GL_FRAMEBUFFER, m_integrateTargets[i]);
		glBindTexture(GL_TEXTURE_2D, m_carry[(i + 1) % 2]);
		integrate.gridSize.w = static_cast<float>(i * kSlicesPerIntegrate);
		integrateShader.setPushConstants(&integrate, sizeof(integrate));
		drawFullscreenQuad();
	}
	glBindTexture(GL_TEXTURE_2D, 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_3D, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);

	m_previousViewProjection = viewProjection;
	m_previousOrigin = origin;
	m_previousDistance = distance;
	m_hasHistory = true;
}

void GLVolumetricFog::bindForSampling() const {
	glActiveTexture(GL_TEXTURE0 + SAMPLER_BINDING_FOG_GRID);
	glBindTexture(GL_TEXTURE_3D, m_integrated != 0 ? m_integrated : m_empty);
	glActiveTexture(GL_TEXTURE0);
}

}  // namespace bird::gl
