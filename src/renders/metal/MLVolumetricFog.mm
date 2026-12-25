#include "MLVolumetricFog.h"

#include <cmath>
#include <stdexcept>

#include "../../util/ResourceManager.h"

namespace bird::metal {

namespace {

/** Share of the new sample once history exists: about twenty frames of memory. */
constexpr float kNewSampleShare = 0.05f;
/** Low-discrepancy step between the depths sampled by successive frames. */
constexpr double kGoldenRatio = 0.61803398874989;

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

/** @param depth Slices of a 3D texture, or 0 for a 2D one. */
MLTextureBinding createTarget(uint32_t width, uint32_t height, uint32_t depth) {
	MLContext& context = MLContext::current();
	MTLTextureDescriptor* description = [MTLTextureDescriptor new];
	description.textureType = depth > 0 ? MTLTextureType3D : MTLTextureType2D;
	description.pixelFormat = MTLPixelFormatRGBA16Float;
	description.width = width;
	description.height = height;
	description.depth = depth > 0 ? depth : 1;
	description.storageMode = MTLStorageModePrivate;
	description.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	id<MTLTexture> texture = [context.device() newTextureWithDescriptor:description];
	if (texture == nil) throw std::runtime_error("MLVolumetricFog: cannot create the fog grid");
	texture.label = depth > 0 ? @"Fog grid" : @"Fog carry";
	MLSamplerOptions sampling;
	sampling.clamp = true;
	return {texture, context.sampler(sampling)};
}

}  // namespace

MLVolumetricFog::MLVolumetricFog(ResourceManager& resources)
	: m_scatterShader(resources.loadShader(
			  "assets/shaders/passthrough.vert", "assets/shaders/fog_scatter.frag")),
	  m_integrateShader(resources.loadShader(
			  "assets/shaders/passthrough.vert", "assets/shaders/fog_integrate.frag")) {}

void MLVolumetricFog::resize(const fog::GridSize& size) {
	if (size == m_size) return;
	m_hasHistory = false;
	m_size = {0, 0, 0};
	for (MLTextureBinding& grid : m_scattering) {
		grid = createTarget(size.width, size.height, size.depth);
	}
	for (MLTextureBinding& carry : m_carry) carry = createTarget(size.width, size.height, 0);
	m_integrated = createTarget(size.width, size.height, size.depth);
	m_size = size;
}

void MLVolumetricFog::fill(
		const Matrix4& viewProjection, const WorldVector3& origin, float distance) {
	if (m_size.depth == 0) throw std::logic_error("MLVolumetricFog: resize() before fill()");
	const bool useHistory = m_hasHistory && distance == m_previousDistance;
	m_current = 1 - m_current;
	m_frame++;
	const Vector4 grid(static_cast<float>(m_size.width), static_cast<float>(m_size.height),
			static_cast<float>(m_size.depth), 0.0f);
	scatter(grid, origin, useHistory);
	integrate(grid, distance);
	m_previousViewProjection = viewProjection;
	m_previousOrigin = origin;
	m_previousDistance = distance;
	m_hasHistory = true;
}

void MLVolumetricFog::scatter(const Vector4& grid, const WorldVector3& origin, bool useHistory) {
	ScatterPushConstants push;
	// This frame's coordinates count from another origin than the last one's.
	push.previousViewProjection =
			glm::translate(m_previousViewProjection, Vector3(origin - m_previousOrigin));
	push.gridSize = grid;
	push.sampling = Vector4(static_cast<float>(std::fmod(m_frame * kGoldenRatio, 1.0)),
			useHistory ? kNewSampleShare : 1.0f, 0.0f, 0.0f);
	MLShader& shader = native(*m_scatterShader);
	bindTexture(0, MLTextureKind::Volume, m_scattering[1 - m_current]);
	for (uint32_t first = 0; first < m_size.depth; first += kSlicesPerScatter) {
		MLPassBuilder pass;
		for (uint32_t i = 0; i < kSlicesPerScatter && first + i < m_size.depth; i++) {
			pass.color(m_scattering[m_current].texture, MTLLoadActionDontCare).plane(first + i);
		}
		push.gridSize.w = static_cast<float>(first);
		shader.setPushConstants(&push, sizeof(push));
		MLRenderEncoder encoder(pass, "Fog scattering");
		encoder.setProgram(shader);
		encoder.drawFullscreenQuad();
	}
}

void MLVolumetricFog::integrate(const Vector4& grid, float distance) {
	IntegratePushConstants push{grid, Vector4(distance, 0.0f, 0.0f, 0.0f)};
	MLShader& shader = native(*m_integrateShader);
	bindTexture(0, MLTextureKind::Volume, m_scattering[m_current]);
	uint32_t carry = 0;
	for (uint32_t first = 0; first < m_size.depth; first += kSlicesPerIntegrate) {
		MLPassBuilder pass;
		for (uint32_t i = 0; i < kSlicesPerIntegrate; i++) {
			if (first + i < m_size.depth) {
				pass.color(m_integrated.texture, MTLLoadActionDontCare).plane(first + i);
			} else {
				pass.skip();
			}
		}
		// The shader writes the running sum after the slices.
		pass.color(m_carry[carry].texture, MTLLoadActionDontCare);
		bindTexture(1, MLTextureKind::Flat, m_carry[1 - carry]);
		push.gridSize.w = static_cast<float>(first);
		shader.setPushConstants(&push, sizeof(push));
		MLRenderEncoder encoder(pass, "Fog integration");
		encoder.setProgram(shader);
		encoder.drawFullscreenQuad();
		carry = 1 - carry;
	}
}

void MLVolumetricFog::bindForSampling() const {
	// Unbound, the slot reads opaque black: no light, nothing hidden.
	bindTexture(SAMPLER_BINDING_FOG_GRID, MLTextureKind::Volume,
			m_size.depth > 0 ? m_integrated : MLTextureBinding{});
}

}  // namespace bird::metal
