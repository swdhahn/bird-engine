#include "ShaderMaterial.h"

#include <stdexcept>
#include <utility>

#include "../../scene/WorldObject.h"
#include "../../util/ResourceManager.h"
#include "Shader.h"

namespace bird {

namespace {

constexpr const char* kRigidVertexShader = "assets/shaders/mesh.vert";
constexpr const char* kSkinnedVertexShader = "assets/shaders/mesh_skinned.vert";

}  // namespace

ShaderMaterial::ShaderMaterial(std::string fragmentShaderPath)
	: m_fragmentShaderPath(std::move(fragmentShaderPath)), m_vertexShaderPath(kRigidVertexShader) {
	if (m_fragmentShaderPath.empty()) {
		throw std::invalid_argument("ShaderMaterial: fragment shader path is empty");
	}
}

ShaderMaterial::~ShaderMaterial() = default;

_ref<ShaderMaterial> ShaderMaterial::create(const std::string& fragmentShaderPath) {
	return std::make_shared<ShaderMaterial>(fragmentShaderPath);
}

uint32_t ShaderMaterial::requireIndex(uint32_t index, uint32_t count, const char* what) {
	if (index >= count) {
		throw std::out_of_range(std::string("ShaderMaterial: ") + what + " " +
								std::to_string(index) + " exceeds the limit of " +
								std::to_string(count));
	}
	return index;
}

ShaderMaterial& ShaderMaterial::setVertexShader(const std::string& path) {
	if (path.empty()) {
		throw std::invalid_argument("ShaderMaterial: vertex shader path is empty");
	}
	m_vertexShaderPath = path;
	m_rigidProgram = nullptr;
	return *this;
}

ShaderMaterial& ShaderMaterial::setParameter(uint32_t index, const Vector4& value) {
	m_parameters.params[requireIndex(index, kParameterCount, "parameter")] = value;
	m_parametersDirty = true;
	return *this;
}

const Vector4& ShaderMaterial::getParameter(uint32_t index) const {
	return m_parameters.params[requireIndex(index, kParameterCount, "parameter")];
}

ShaderMaterial& ShaderMaterial::setCustomTexture(uint32_t unit,
												 std::shared_ptr<Texture> texture) {
	setTexture(static_cast<TextureSlot>(requireIndex(unit, kTextureCount, "texture unit")),
			   std::move(texture));
	return *this;
}

const std::shared_ptr<Texture>& ShaderMaterial::getCustomTexture(uint32_t unit) const {
	return getTexture(
		static_cast<TextureSlot>(requireIndex(unit, kTextureCount, "texture unit")));
}

Shader* ShaderMaterial::getSurfaceProgram(bool skinned) {
	std::shared_ptr<Shader>& program = skinned ? m_skinnedProgram : m_rigidProgram;
	if (!program) {
		if (RESOURCE_MANAGER == nullptr) {
			throw std::logic_error("ShaderMaterial: no ResourceManager to load shaders");
		}
		// The ResourceManager caches programs, so materials sharing a
		// shader share one program (and its hot reloads).
		program = RESOURCE_MANAGER->loadShader(
			skinned ? kSkinnedVertexShader : m_vertexShaderPath, m_fragmentShaderPath);
	}
	return program.get();
}

void ShaderMaterial::bindCustomResources() {
	if (!m_parameterBuffer) {
		auto initial = std::make_unique<CustomMaterialUBOData[]>(1);
		initial[0] = m_parameters;
		m_parameterBuffer =
			BufferBuilder<CustomMaterialUBOData>(BUFFER_UNIFORM | BUFFER_STAGED)
				.data(std::move(initial), 1)
				.bindingPoint(UBO_BINDING_CUSTOM_MATERIAL)
				.build();
	} else if (m_parametersDirty) {
		m_parameterBuffer->update(&m_parameters, 1, 0);
	}
	m_parametersDirty = false;
	m_parameterBuffer->bindToBindingPoint();
}

}  // namespace bird
