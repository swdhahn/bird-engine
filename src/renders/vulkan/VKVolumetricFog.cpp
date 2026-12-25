#include "VKVolumetricFog.h"

#include <cmath>
#include <stdexcept>

#include "../generic/GpuLayouts.h"
#include "VKContext.h"

namespace bird::vk {

namespace {

/** Share of the new sample once history exists: about twenty frames of memory. */
constexpr float kNewSampleShare = 0.05f;
/** Low-discrepancy step between the depths sampled by successive frames. */
constexpr double kGoldenRatio = 0.61803398874989;
/** Columns per workgroup along each side, as in the shaders. */
constexpr uint32_t kGroupSize = 8;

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

VKVolumetricFog::VKVolumetricFog(VKContext& context)
	: m_context(context),
	  m_scatterShader({{"assets/shaders/fog_scatter.comp", COMPUTE}}),
	  m_integrateShader({{"assets/shaders/fog_integrate.comp", COMPUTE}}) {}

std::unique_ptr<VKImage> VKVolumetricFog::createGrid() const {
	VKSampling sampling;
	sampling.clampToEdge = true;
	VKImageDescription description;
	description.format = VK_FORMAT_R16G16B16A16_SFLOAT;
	description.extent = {m_size.width, m_size.height, m_size.depth};
	description.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
	description.viewType = VK_IMAGE_VIEW_TYPE_3D;
	description.sampler = m_context.samplers().get(sampling);
	return std::make_unique<VKImage>(m_context.device(), description);
}

void VKVolumetricFog::resize(const fog::GridSize& size) {
	if (size == m_size) return;
	m_size = size;
	for (auto& grid : m_scattering) grid = createGrid();
	m_integrated = createGrid();
	m_hasHistory = false;
}

void VKVolumetricFog::fill(VKCommands& commands, const Matrix4& viewProjection,
		const WorldVector3& origin, float distance) {
	if (!m_integrated) throw std::logic_error("VKVolumetricFog: resize() before fill()");
	const bool useHistory = m_hasHistory && distance == m_previousDistance;
	m_current = 1 - m_current;
	m_frame++;
	VKImage& scattering = *m_scattering[m_current];
	VKImage& history = *m_scattering[1 - m_current];
	const Vector4 grid(static_cast<float>(m_size.width), static_cast<float>(m_size.height),
			static_cast<float>(m_size.depth), 0.0f);
	const uint32_t groupsX = (m_size.width + kGroupSize - 1) / kGroupSize;
	const uint32_t groupsY = (m_size.height + kGroupSize - 1) / kGroupSize;
	VKStorageBindings storage;

	ScatterPushConstants scatter;
	// This frame's coordinates count from another origin than the last one's.
	scatter.previousViewProjection =
			glm::translate(m_previousViewProjection, Vector3(origin - m_previousOrigin));
	scatter.gridSize = grid;
	scatter.sampling = Vector4(static_cast<float>(std::fmod(m_frame * kGoldenRatio, 1.0)),
			useHistory ? kNewSampleShare : 1.0f, 0.0f, 0.0f);
	commands.transition({{&history, VKUse::Sampled}, {&scattering, VKUse::Storage}});
	commands.bindTexture(0, history.sampled());
	m_scatterShader.setPushConstants(&scatter, sizeof(scatter));
	storage.image = &scattering;
	commands.dispatch(m_scatterShader, storage, groupsX, groupsY, m_size.depth);

	const IntegratePushConstants integrate{grid, Vector4(distance, 0.0f, 0.0f, 0.0f)};
	commands.transition({{&scattering, VKUse::Sampled}, {m_integrated.get(), VKUse::Storage}});
	commands.bindTexture(0, scattering.sampled());
	m_integrateShader.setPushConstants(&integrate, sizeof(integrate));
	storage.image = m_integrated.get();
	commands.dispatch(m_integrateShader, storage, groupsX, groupsY, 1);

	commands.transition(*m_integrated, VKUse::Sampled);
	commands.bindTexture(0, m_context.emptyTexture(0));
	commands.bindTexture(SAMPLER_BINDING_FOG_GRID, m_integrated->sampled());

	m_previousViewProjection = viewProjection;
	m_previousOrigin = origin;
	m_previousDistance = distance;
	m_hasHistory = true;
}

}  // namespace bird::vk
