#include "MLIBLEnvironment.h"

#include <algorithm>
#include <glm/gtc/packing.hpp>
#include <optional>
#include <stdexcept>
#include <vector>

#include "../../Application.h"
#include "../../platform/VFS.h"
#include "../../util/ResourceManager.h"
#include "../../util/stb_image.h"
#include "../generic/Buffer.h"
#include "../generic/PrimitiveMeshes.h"
#include "MLRenderEncoder.h"

namespace bird::metal {

namespace {

constexpr uint32_t kFaces = 6;

struct SharedResources {
	std::shared_ptr<Mesh> cube;
	MLTextureBinding brdfTable;
};

SharedResources& shared() {
	static SharedResources resources;
	return resources;
}

ResourceManager& requireResourceManager() {
	if (RESOURCE_MANAGER == nullptr) {
		throw std::logic_error("MLIBLEnvironment: ResourceManager must be initialized first.");
	}
	return *RESOURCE_MANAGER;
}

MLTextureBinding createMap(MTLTextureDescriptor* description, NSString* label) {
	description.storageMode = MTLStorageModePrivate;
	description.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	MLContext& context = MLContext::current();
	id<MTLTexture> texture = [context.device() newTextureWithDescriptor:description];
	if (texture == nil) throw std::runtime_error("MLIBLEnvironment: cannot create a texture");
	texture.label = label;
	MLSamplerOptions sampling;
	sampling.clamp = true;
	sampling.mipmapped = texture.mipmapLevelCount > 1;
	return {texture, context.sampler(sampling)};
}

MLTextureBinding createCubemap(uint32_t size, bool mipmapped, NSString* label) {
	return createMap([MTLTextureDescriptor
							 textureCubeDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
															 size:size
														mipmapped:mipmapped],
			label);
}

/** Draws a cube around the viewpoint into each face of one level. */
template <typename PushConstants>
void renderFaces(const MLTextureBinding& target, uint32_t level, Shader& shader,
		PushConstants push, const char* name) {
	const auto captures = ibl::cubemapCaptureViewProjections();
	MLShader& program = native(shader);
	for (uint32_t face = 0; face < kFaces; face++) {
		push.viewProjection = captures[face];
		program.setPushConstants(&push, sizeof(push));
		MLRenderEncoder encoder(
				MLPassBuilder().color(target.texture, MTLLoadActionClear).face(level, face), name);
		encoder.setProgram(program);
		MLIBLEnvironment::drawUnitCube(encoder);
	}
}

const MLTextureBinding& brdfTable() {
	MLTextureBinding& table = shared().brdfTable;
	if (table.texture == nil) {
		auto shader = requireResourceManager().loadShader(
				"assets/shaders/passthrough.vert", "assets/shaders/ibl_brdf_lut.frag");
		table = createMap([MTLTextureDescriptor
								  texture2DDescriptorWithPixelFormat:MTLPixelFormatRG16Float
															   width:ibl::kBrdfLutSize
															  height:ibl::kBrdfLutSize
														   mipmapped:NO],
				@"BRDF table");
		MLRenderEncoder encoder(
				MLPassBuilder().color(table.texture, MTLLoadActionClear), "BRDF table");
		encoder.setProgram(native(*shader));
		encoder.drawFullscreenQuad();
	}
	return table;
}

/** Converts float pixels to the half floats the maps store. O(pixels). */
std::vector<uint64_t> toHalfFloats(const float* pixels, size_t count, uint32_t channels) {
	std::vector<uint64_t> halves(count);
	for (size_t i = 0; i < count; i++) {
		const float* source = pixels + i * channels;
		halves[i] = glm::packHalf4x16(
				Vector4(source[0], source[1], source[2], channels == 4 ? source[3] : 1.0f));
	}
	return halves;
}

struct FloatImage {
	std::unique_ptr<float, void (*)(void*)> pixels{nullptr, stbi_image_free};
	uint32_t width = 0;
	uint32_t height = 0;
};

/** Decodes an image to RGBA. @throws std::runtime_error when it cannot. */
FloatImage readImage(const std::string& path, bool flip) {
	const std::optional<std::vector<uint8_t>> bytes = platform::VFS::get().readFile(path);
	if (!bytes || bytes->empty()) {
		throw std::runtime_error("MLIBLEnvironment: failed to read " + path);
	}
	int width = 0, height = 0, channels = 0;
	FloatImage image;
	stbi_set_flip_vertically_on_load(flip);
	image.pixels.reset(stbi_loadf_from_memory(bytes->data(), static_cast<int>(bytes->size()),
			&width, &height, &channels, 4));
	stbi_set_flip_vertically_on_load(false);
	if (!image.pixels || width <= 0 || height <= 0) {
		throw std::runtime_error("MLIBLEnvironment: failed to decode " + path);
	}
	image.width = static_cast<uint32_t>(width);
	image.height = static_cast<uint32_t>(height);
	return image;
}

}  // namespace

MLIBLEnvironment::MLIBLEnvironment(const MLTextureBinding& environment,
		const MLTextureBinding& irradiance, const MLTextureBinding& prefilter,
		const IBLQualitySettings& quality)
	: EnvironmentMap(quality.environmentSize, quality.irradianceSize, quality.prefilterSize,
			  quality.prefilterMipLevels),
	  m_environment(environment),
	  m_irradiance(irradiance),
	  m_prefilter(prefilter) {}

void MLIBLEnvironment::drawUnitCube(MLRenderEncoder& encoder) {
	std::shared_ptr<Mesh>& cube = shared().cube;
	if (!cube) {
		PrimitiveGeometry geometry;
		for (uint32_t corner = 0; corner < 8; corner++) {
			for (uint32_t axis = 0; axis < 3; axis++) {
				geometry.positions.push_back((corner >> axis & 1) != 0 ? 1.0f : -1.0f);
			}
		}
		geometry.indices = {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5,
				0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3};
		cube = buildPositionMesh(geometry);
	}
	encoder.draw(native(*cube));
}

void MLIBLEnvironment::bindForSampling(const EnvironmentMap* environment) {
	MLTextureBinding irradiance, prefilter, brdf;
	if (environment != nullptr) {
		const auto& maps = static_cast<const MLIBLEnvironment&>(*environment);
		irradiance = maps.m_irradiance;
		prefilter = maps.m_prefilter;
		brdf = brdfTable();
	}
	bindTexture(SAMPLER_BINDING_IBL_IRRADIANCE, MLTextureKind::Cube, irradiance);
	bindTexture(SAMPLER_BINDING_IBL_PREFILTER, MLTextureKind::Cube, prefilter);
	bindTexture(SAMPLER_BINDING_IBL_BRDF_LUT, MLTextureKind::Flat, brdf);
}

void MLIBLEnvironment::releaseSharedResources() {
	shared() = {};
}

std::shared_ptr<MLIBLEnvironment> MLIBLEnvironment::bake(
		const MLTextureBinding& environment, const IBLQualitySettings& quality) {
	ResourceManager& resources = requireResourceManager();
	auto irradianceShader = resources.loadShader(
			"assets/shaders/ibl_cubemap.vert", "assets/shaders/ibl_irradiance.frag");
	auto prefilterShader = resources.loadShader(
			"assets/shaders/ibl_cubemap.vert", "assets/shaders/ibl_prefilter.frag");

	// The prefilter samples smaller levels, which avoids fireflies.
	id<MTLBlitCommandEncoder> mipmaps = [MLContext::current().commandBuffer() blitCommandEncoder];
	[mipmaps generateMipmapsForTexture:environment.texture];
	[mipmaps endEncoding];
	bindTexture(0, MLTextureKind::Cube, environment);

	const MLTextureBinding irradiance =
			createCubemap(quality.irradianceSize, false, @"Irradiance");
	renderFaces(irradiance, 0, *irradianceShader, IBLCubemapPushConstants{}, "Irradiance");

	const MLTextureBinding prefilter = createCubemap(quality.prefilterSize, true, @"Prefilter");
	const uint32_t levels = std::min(
			quality.prefilterMipLevels, static_cast<uint32_t>(prefilter.texture.mipmapLevelCount));
	for (uint32_t level = 0; level < levels; level++) {
		IBLPrefilterPushConstants push{};
		push.params = Vector4(ibl::prefilterRoughnessForMip(level, quality.prefilterMipLevels),
				static_cast<float>(quality.environmentSize), 0.0f, 0.0f);
		renderFaces(prefilter, level, *prefilterShader, push, "Prefilter");
	}
	brdfTable();  // so the first frame does not have to
	return std::shared_ptr<MLIBLEnvironment>(
			new MLIBLEnvironment(environment, irradiance, prefilter, quality));
}

std::shared_ptr<MLIBLEnvironment> MLIBLEnvironment::createProcedural(
		const SkyboxProceduralParams& params, const IBLQualitySettings& requested) {
	@autoreleasepool {
		const IBLQualitySettings quality = ibl::sanitizeQualitySettings(requested);
		auto shader = requireResourceManager().loadShader(
				"assets/shaders/ibl_cubemap.vert", "assets/shaders/ibl_procedural_sky.frag");
		auto sky = std::make_unique<ProceduralSkyUBOData[]>(1);
		sky[0] = ibl::packProceduralSkyUBO(params);
		auto block = BufferBuilder<ProceduralSkyUBOData>(BUFFER_UNIFORM | BUFFER_STAGED)
							 .data(std::move(sky), 1)
							 .bindingPoint(UBO_BINDING_MATERIAL)
							 .build();
		block->bindToBindingPoint();
		const MLTextureBinding environment =
				createCubemap(quality.environmentSize, true, @"Environment");
		renderFaces(environment, 0, *shader, IBLCubemapPushConstants{}, "Procedural sky");
		return bake(environment, quality);
	}
}

std::shared_ptr<MLIBLEnvironment> MLIBLEnvironment::createFromEquirectangularPixels(
		const float* pixels, uint32_t width, uint32_t height, uint32_t channels,
		const IBLQualitySettings& requested) {
	if (pixels == nullptr || width == 0 || height == 0) {
		throw std::invalid_argument(
				"MLIBLEnvironment::createFromEquirectangularPixels: valid pixels and non-zero "
				"dimensions are required.");
	}
	if (channels != 3 && channels != 4) {
		throw std::invalid_argument(
				"MLIBLEnvironment::createFromEquirectangularPixels: channels must be 3 (RGB) or 4 "
				"(RGBA).");
	}
	@autoreleasepool {
		const IBLQualitySettings quality = ibl::sanitizeQualitySettings(requested);
		auto shader = requireResourceManager().loadShader(
				"assets/shaders/ibl_cubemap.vert", "assets/shaders/ibl_equirect_to_cube.frag");
		const MLTextureBinding image =
				createMap([MTLTextureDescriptor
								  texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
															   width:width
															  height:height
														   mipmapped:NO],
						@"Equirectangular environment");
		const std::vector<uint64_t> halves =
				toHalfFloats(pixels, static_cast<size_t>(width) * height, channels);
		uploadPixels(image.texture, 0, halves.data(), sizeof(uint64_t),
				MTLRegionMake2D(0, 0, width, height));
		bindTexture(0, MLTextureKind::Flat, image);
		const MLTextureBinding environment =
				createCubemap(quality.environmentSize, true, @"Environment");
		renderFaces(environment, 0, *shader, IBLCubemapPushConstants{}, "Equirectangular to cube");
		bindTexture(0, MLTextureKind::Flat, {});  // lets go of the image
		return bake(environment, quality);
	}
}

std::shared_ptr<MLIBLEnvironment> MLIBLEnvironment::createFromEquirectangular(
		const std::string& path, const IBLQualitySettings& quality) {
	const FloatImage image = readImage(path, true);
	return createFromEquirectangularPixels(
			image.pixels.get(), image.width, image.height, 4, quality);
}

std::shared_ptr<MLIBLEnvironment> MLIBLEnvironment::createFromCubemapFaces(
		const std::array<std::string, 6>& facePaths, const IBLQualitySettings& requested) {
	@autoreleasepool {
		IBLQualitySettings quality = ibl::sanitizeQualitySettings(requested);
		MLTextureBinding environment;
		for (uint32_t face = 0; face < kFaces; face++) {
			const FloatImage image = readImage(facePaths[face], false);
			if (image.width != image.height) {
				throw std::runtime_error(
						"MLIBLEnvironment: a cubemap face must be square: " + facePaths[face]);
			}
			if (face == 0) {
				quality.environmentSize = image.width;
				environment = createCubemap(image.width, true, @"Environment");
			} else if (image.width != quality.environmentSize) {
				throw std::runtime_error(
						"MLIBLEnvironment: all six cubemap faces must have identical dimensions.");
			}
			const std::vector<uint64_t> halves = toHalfFloats(
					image.pixels.get(), static_cast<size_t>(image.width) * image.height, 4);
			uploadPixels(environment.texture, face, halves.data(), sizeof(uint64_t),
					MTLRegionMake2D(0, 0, image.width, image.height));
		}
		return bake(environment, quality);
	}
}

}  // namespace bird::metal
