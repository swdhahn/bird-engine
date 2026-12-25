#include "VKDrawCommands.h"

#include "../GraphicsPipeline.h"
#include "../generic/FrameStats.h"
#include "VKContext.h"
#include "VKMesh.h"
#include "VKTexture.h"

namespace bird::vk {

namespace {

constexpr uint32_t kTransformBinding = VKMesh::kStreamCount;

const VKMeshLayouts& meshLayouts() {
	static const VKMeshLayouts layouts({}, {});
	return layouts;
}

/** A mesh's streams with the transforms of include/instance_transform.glsl. */
const VKMeshLayouts& instancedLayouts() {
	constexpr uint32_t kFirstLocation = 7;
	constexpr VkFormat kRow = VK_FORMAT_R32G32B32A32_SFLOAT;
	static const VKMeshLayouts layouts(
			{{kTransformBinding, sizeof(Matrix3x4), VK_VERTEX_INPUT_RATE_INSTANCE}},
			{{kFirstLocation, kTransformBinding, kRow, 0},
					{kFirstLocation + 1, kTransformBinding, kRow, sizeof(Vector4)},
					{kFirstLocation + 2, kTransformBinding, kRow, 2 * sizeof(Vector4)}});
	return layouts;
}

}  // namespace

void bindMaterial(VKCommands& commands, Material& material) {
	material.acquireUniformBuffer()->bindToBindingPoint();
	material.bindCustomResources();
	for (uint32_t slot = 0; slot < static_cast<uint32_t>(TextureSlot::Count); slot++) {
		const auto& texture = material.getTexture(static_cast<TextureSlot>(slot));
		// A slot left as the last pass had it could hold another kind of image.
		commands.bindTexture(slot, texture ? sampledImage(*texture)
										   : VKContext::current().emptyTexture(slot));
	}
}

VKCull materialCull(const Material& material) {
	return material.isDoubleSided() ? VKCull::None : VKCull::Back;
}

void drawMesh(VKCommands& commands, const VKShader& program, const Mesh& mesh) {
	const auto& source = static_cast<const VKMesh&>(mesh);
	const uint32_t streams = source.streamMask() & program.vertexInputMask();
	commands.setVertexLayout(meshLayouts()[streams]);
	source.bind(commands, streams);
	commands.drawIndexed(source.indexCount());
	frame_stats::recordDraw(source.indexCount() / 3);
}

VKSlice uploadTransforms(const std::vector<RenderItem>& items, const DrawBatches& batches) {
	if (items.empty()) return {};
	const VKSlice slice = VKContext::current().frames().memory().allocate(
			items.size() * sizeof(Matrix3x4), alignof(Vector4));
	auto* rows = static_cast<Matrix3x4*>(slice.data);
	for (const uint32_t index : batches.order()) {
		*rows++ = Matrix3x4(glm::transpose(items[index].model));
	}
	return slice;
}

void drawInstances(VKCommands& commands, const VKShader& program, const Mesh& mesh,
		const VKSlice& transforms, const DrawBatch& batch) {
	const auto& source = static_cast<const VKMesh&>(mesh);
	const uint32_t streams = source.streamMask() & program.vertexInputMask();
	commands.setVertexLayout(instancedLayouts()[streams]);
	source.bind(commands, streams);
	commands.bindVertexBuffer(kTransformBinding, transforms.buffer, transforms.offset);
	commands.drawIndexed(source.indexCount(), batch.count, 0, batch.first);
	frame_stats::recordDraw(uint64_t{source.indexCount() / 3} * batch.count);
}

void drawItems(VKCommands& commands, const std::vector<RenderItem>& items,
		VKMeshPrograms& programs, VKRenderState state) {
	DrawBatches batches;
	batches.build(items, DrawGrouping::ByMaterial);
	const VKSlice transforms = uploadTransforms(items, batches);
	const Material* bound = nullptr;
	for (const DrawBatch& batch : batches.batches()) {
		const RenderItem& first = items[batches.order()[batch.first]];
		if (first.material != bound) {
			bindMaterial(commands, *first.material);
			state.cull = materialCull(*first.material);
			commands.setState(state);
			bound = first.material;
		}
		if (programs.canInstance(first)) {
			drawInstances(commands, programs.prepareInstanced(commands), *first.mesh, transforms,
					batch);
			continue;
		}
		for (uint32_t i = 0; i < batch.count; i++) {
			const RenderItem& item = items[batches.order()[batch.first + i]];
			const VKShader& program = programs.prepare(commands, item);
			commands.pushConstants(ObjectPushConstants{item.model});
			drawMesh(commands, program, *item.mesh);
		}
	}
}

void drawFullscreenQuad(VKCommands& commands, const VKShader& program) {
	drawMesh(commands, program, *GraphicsPipeline::s_quad_mesh);
}

}  // namespace bird::vk
