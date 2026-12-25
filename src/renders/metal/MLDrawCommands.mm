#include "MLDrawCommands.h"

namespace bird::metal {

void bindMaterial(Material& material, MLRenderEncoder& encoder) {
	material.acquireUniformBuffer()->bindToBindingPoint();
	material.bindCustomResources();
	for (uint32_t slot = 0; slot < static_cast<uint32_t>(TextureSlot::Count); slot++) {
		const auto& texture = material.getTexture(static_cast<TextureSlot>(slot));
		if (texture) bindTexture(slot, *texture);
	}
	encoder.setCull(material.isDoubleSided() ? MLCull::None : MLCull::Back);
}

void drawItem(const RenderItem& item, MLMeshPrograms& programs, MLRenderEncoder& encoder) {
	MLShader& program = programs.prepare(item);
	const ObjectPushConstants object{item.model};
	program.setPushConstants(&object, sizeof(object));
	encoder.setProgram(program, !programs.mayDiscard(item));
	encoder.draw(native(*item.mesh));
}

void drawItems(const std::vector<RenderItem>& items, MLMeshPrograms& programs,
		MLRenderEncoder& encoder) {
	const Material* bound = nullptr;
	for (const RenderItem& item : items) {
		if (item.material != bound) {
			bindMaterial(*item.material, encoder);
			bound = item.material;
		}
		drawItem(item, programs, encoder);
	}
}

}  // namespace bird::metal
