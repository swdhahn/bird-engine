#include <gtest/gtest.h>

#include "util/ResourceManager.h"

using bird::ResourceManager;

TEST(ResourceManagerPaths, OneTextureHasOnePathFromEveryFolder) {
	const std::string shared = "assets/Textures/Kingdom/Atlas.png";
	const std::string relative = "../../Textures/Kingdom/Atlas.png";
	EXPECT_EQ(ResourceManager::siblingPath("assets/Items/Food/Bread.glb0.mat", relative), shared);
	EXPECT_EQ(ResourceManager::siblingPath("assets/Items/Books/Pen.glb0.mat", relative), shared);
	EXPECT_EQ(ResourceManager::siblingPath("assets/Items/Pen.glb0.mat", "Pen.png"),
			"assets/Items/Pen.png");
	EXPECT_EQ(ResourceManager::siblingPath("Pen.glb0.mat", "Pen.png"), "Pen.png");
}
