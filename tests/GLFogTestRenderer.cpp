#include <gtest/gtest.h>

#include "FogTestRenderer.h"
#include "GLTestContext.h"
#include "renders/opengl/GLCapabilities.h"
#include "renders/opengl/GLSkinning.h"
#include "renders/opengl/passes/GLFogPass.h"
#include "renders/opengl/passes/GLShadowPass.h"
#include "util/ResourceManager.h"

using namespace bird;

namespace {

class GLFogTestRenderer final : public FogTestRenderer {
   public:
	explicit GLFogTestRenderer(std::unique_ptr<GLTestContext> context)
		: m_context(std::move(context)),
		  m_quad(GRAPHICS_PIPELINE_OPENGL),
		  m_targets(kWidth, kHeight, nullptr),
		  m_shadows(prepared(), shadowSettings(), m_skinning),
		  m_fog(m_resources),
		  m_globals(block<GlobalUBOData>(UBO_BINDING_GLOBAL)),
		  m_lights(block<LightsUBOData>(UBO_BINDING_LIGHTS)) {}

   protected:
	void drawFrame(const Frame& frame) override {
		GlobalUBOData globals = frame.globals;
		m_globals->update(&globals, 1, 0);
		m_globals->bindToBindingPoint();
		m_shadows.execute(frame.shadows, {}, m_state, [&](const ShadowView&) {
			glClearDepth(frame.view.occluded ? 0.0 : 1.0);
			glClear(GL_DEPTH_BUFFER_BIT);
			glClearDepth(1.0);
		});
		m_shadows.bindForSampling();
		LightsUBOData lights = frame.lightsBlock;
		m_lights->update(&lights, 1, 0);
		m_lights->bindToBindingPoint();

		m_state.setDepthWrite(true);
		m_targets.gBuffer().bindForDrawing();
		glClearDepth(frame.depth);
		glClear(GL_DEPTH_BUFFER_BIT);
		glClearDepth(1.0);
		m_targets.hdr().bindForDrawing();
		glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);

		m_fog.prepare(
				frame.view.environment, frame.lights, frame.view.volumes, frame.fog, m_state);
		m_fog.execute(m_targets, m_state);
	}

	std::vector<Vector4> readImage() override {
		std::vector<Vector4> pixels(kWidth * kHeight);
		m_targets.hdr().bindForDrawing();
		glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_FLOAT, pixels.data());
		EXPECT_EQ(glGetError(), static_cast<GLenum>(GL_NO_ERROR));
		return pixels;
	}

   private:
	ResourceManager& prepared() {
		m_resources.init();
		return m_resources;
	}
	template <typename Block>
	static std::unique_ptr<Buffer<Block>> block(uint32_t binding) {
		return BufferBuilder<Block>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
				.data(std::make_unique<Block[]>(1), 1)
				.bindingPoint(binding)
				.build();
	}

	std::unique_ptr<GLTestContext> m_context;
	QuadPipeline m_quad;
	ResourceManager m_resources;
	gl::GLRenderState m_state;
	gl::GLRenderTargets m_targets;
	gl::GLSkinningBlock m_skinning;
	gl::GLShadowPass m_shadows;
	gl::GLFogPass m_fog;
	std::unique_ptr<Buffer<GlobalUBOData>> m_globals;
	std::unique_ptr<Buffer<LightsUBOData>> m_lights;
};

}  // namespace

std::unique_ptr<FogTestRenderer> createGLFogTestRenderer() {
	auto context = std::make_unique<GLTestContext>();
	if (!context->available()) throw RendererUnavailable("no OpenGL context: " + context->error());
	if (!gl::GLCapabilities::current().volumetricFog) throw RendererUnavailable("no 3D targets");
	return std::make_unique<GLFogTestRenderer>(std::move(context));
}
