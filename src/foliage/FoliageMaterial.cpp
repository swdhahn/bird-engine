#include "FoliageMaterial.h"

#include <stdexcept>

namespace bird {

FoliageMaterial::FoliageMaterial(std::string vertexShaderPath, std::string fragmentShaderPath)
	: ShaderMaterial(std::move(fragmentShaderPath)),
	  m_vertexShaderPath(std::move(vertexShaderPath)) {
	if (m_vertexShaderPath.empty()) {
		throw std::invalid_argument("FoliageMaterial: the vertex shader path is empty");
	}
	setBlendMode(BlendMode::Masked);
	setDoubleSided(true);
	setAlphaCutoff(0.5f);
}

FoliageMaterial::~FoliageMaterial() = default;

_ref<FoliageMaterial> FoliageMaterial::create(
		const std::string& vertexShaderPath, const std::string& fragmentShaderPath) {
	return std::make_shared<FoliageMaterial>(vertexShaderPath, fragmentShaderPath);
}

}  // namespace bird
