#ifndef BIRD_TESTS_FOGTESTRENDERER_H
#define BIRD_TESTS_FOGTESTRENDERER_H

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "renders/GraphicsPipeline.h"
#include "renders/generic/Fog.h"
#include "renders/generic/FogFrame.h"
#include "renders/generic/ShadowPlanner.h"

/** Thrown where this system cannot run a renderer, so that tests skip. */
class RendererUnavailable : public std::runtime_error {
	using std::runtime_error::runtime_error;
};

/** What the camera sees: a white wall at one depth, or the sky, behind fog. */
struct FogTestView {
	static constexpr float kSky = 0.0f;

	bird::WorldEnvironment environment;
	std::vector<bird::LightSnapshot> lights;
	std::vector<bird::fog::VolumeSnapshot> volumes;
	/** View depth of the wall in meters, or kSky. */
	float depth = 50.0f;
	bird::Vector3 camera{0.0f, 6.0f, 0.0f};
	bird::WorldVector3 origin{0.0};
	/** Every directional shadow map reports an occluder. */
	bool occluded = false;
};

/** Runs one renderer's shadow and fog passes on a small image. */
class FogTestRenderer {
   public:
	static constexpr uint32_t kWidth = 96;
	static constexpr uint32_t kHeight = 64;
	static constexpr float kFov = 1.0f;

	virtual ~FogTestRenderer() = default;

	/** Draws the view repeatedly and returns the last image, bottom row first. */
	std::vector<bird::Vector4> draw(const FogTestView& view, int frames);
	/** Pixel at the middle of the image. */
	static bird::Vector4 center(const std::vector<bird::Vector4>& pixels) {
		return pixels[kWidth * (kHeight / 2) + kWidth / 2];
	}

   protected:
	/** What the engine would hand to the passes for a view. */
	struct Frame {
		const FogTestView& view;
		/** The view's lights with their shadows assigned. */
		std::vector<bird::LightSnapshot> lights;
		bird::GlobalUBOData globals{};
		bird::ShadowPlan shadows;
		bird::LightsUBOData lightsBlock{};
		bird::FogFrameInfo fog;
		/** Value of the wall in the depth buffer. */
		float depth = 1.0f;
	};
	static bird::ShadowSettings shadowSettings() {
		return bird::ShadowSettings{512, 512};
	}

	/** Draws the shadows, a white wall and the fog before it. */
	virtual void drawFrame(const Frame& frame) = 0;
	/** The image of the last frame. */
	virtual std::vector<bird::Vector4> readImage() = 0;
};

/** Supplies the shared fullscreen quad without a window of its own. */
class QuadPipeline : public bird::GraphicsPipeline {
   public:
	explicit QuadPipeline(bird::GraphicsPipelineType type) : GraphicsPipeline(type) {
		initializeGraphicSpecifics();
	}
	~QuadPipeline() override {
		releaseGraphicSpecifics();
	}
	void init() override {}
	void cleanUp() override {}
	void renderRootScene(bird::Scene*) override {}
	std::string getName() const override {
		return "quad";
	}
};

/**
 * @param renderer "OpenGL" or "Vulkan".
 * @throws RendererUnavailable when this system cannot run it.
 */
std::unique_ptr<FogTestRenderer> createFogTestRenderer(const std::string& renderer);
std::unique_ptr<FogTestRenderer> createGLFogTestRenderer();
std::unique_ptr<FogTestRenderer> createVKFogTestRenderer();

#endif	// BIRD_TESTS_FOGTESTRENDERER_H
