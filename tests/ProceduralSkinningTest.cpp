#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "animation/skeletal/SkeletalAnimationComponent.h"
#include "animation/skeletal/SkinnedMeshArrays.h"
#include "renders/generic/Material.h"
#include "renders/generic/Mesh.h"
#include "scene/Scene.h"
#include "scene/WorldObject.h"

using namespace bird;

namespace {

constexpr float kEps = 1e-4f;
constexpr uint32_t kRoot = SkeletalAnimationComponent::kRootParent;

/** Two root joints at the origin and x = 2, and a child one unit above the second. */
std::unique_ptr<SkeletalAnimationComponent> threeJoints() {
	return std::make_unique<SkeletalAnimationComponent>(
			std::vector<std::string>{"a", "b", "c"}, std::vector<uint32_t>{kRoot, kRoot, 1},
			std::vector<float>{0, 0, 0, 2, 0, 0, 0, 1, 0},
			std::vector<float>{0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1});
}

/** A live scene holding one object with the component, at the origin. */
struct Holder {
	Scene root;
	WorldObject* object = nullptr;
	SkeletalAnimationComponent* skeleton = nullptr;
	explicit Holder(std::unique_ptr<SkeletalAnimationComponent> component) {
		root.init(nullptr);
		auto owner = std::make_unique<WorldObject>();
		skeleton = component.get();
		owner->addComponent(std::move(component));
		object = owner.get();
		root.addChild(std::move(owner));
	}
};

void expectNear(const Vector3& actual, const Vector3& expected) {
	EXPECT_NEAR(actual.x, expected.x, kEps);
	EXPECT_NEAR(actual.y, expected.y, kEps);
	EXPECT_NEAR(actual.z, expected.z, kEps);
}

/** A unit quad of four vertices with given joints and weights. */
std::shared_ptr<Mesh> quad(const SkeletalAnimationComponent* skeleton,
		std::vector<uint32_t> joints, std::vector<float> weights) {
	return createSkinnedMeshFromArrays({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0}, {0, 1, 2, 0, 2, 3},
			std::make_shared<Material>(), {}, {}, joints, weights, skeleton);
}

}  // namespace

TEST(ProceduralSkinning, BuildsTheSkeletonWithItsRestPoseAsBindPose) {
	Holder holder(threeJoints());
	SkeletalAnimationComponent& skeleton = *holder.skeleton;
	ASSERT_EQ(skeleton.getJointCount(), 3);
	EXPECT_EQ(skeleton.getJointName(2), "c");
	EXPECT_EQ(skeleton.getJointParent(0), -1);
	EXPECT_EQ(skeleton.getJointParent(2), 1);
	expectNear(skeleton.getJointRestPosition(1), Vector3(2, 0, 0));
	skeleton.process(0.0f);
	expectNear(skeleton.getJointWorldPosition(2), Vector3(2, 1, 0));
	// At rest the palette (model * inverseBind) is the identity for every joint.
	for (const Matrix3x4& m : skeleton.getSkinningPalette()) {
		for (int c = 0; c < 3; c++) {
			for (int r = 0; r < 4; r++) {
				EXPECT_NEAR(m[c][r], c == r ? 1.0f : 0.0f, kEps);
			}
		}
	}
}

TEST(ProceduralSkinning, RejectsInconsistentSkeletons) {
	using Names = std::vector<std::string>;
	using Parents = std::vector<uint32_t>;
	using Floats = std::vector<float>;
	const Floats p1{0, 0, 0};
	const Floats r1{0, 0, 0, 1};
	EXPECT_THROW(SkeletalAnimationComponent(Names{}, Parents{}, Floats{}, Floats{}),
			std::invalid_argument);
	EXPECT_THROW(SkeletalAnimationComponent(Names{"a"}, Parents{kRoot, kRoot}, p1, r1),
			std::invalid_argument);
	EXPECT_THROW(SkeletalAnimationComponent(Names{"a"}, Parents{0}, p1, r1),
			std::invalid_argument);	 // a joint cannot parent itself
	EXPECT_THROW(SkeletalAnimationComponent(Names{"a"}, Parents{kRoot}, p1, Floats{0, 0, 0, 0}),
			std::invalid_argument);
	EXPECT_THROW(SkeletalAnimationComponent(Names{"a"}, Parents{kRoot},
						 Floats{std::numeric_limits<float>::quiet_NaN(), 0, 0}, r1),
			std::invalid_argument);
	EXPECT_THROW(SkeletalAnimationComponent(Names{"a", "a"}, Parents{kRoot, kRoot},
						 Floats{0, 0, 0, 0, 0, 0}, Floats{0, 0, 0, 1, 0, 0, 0, 1}),
			std::invalid_argument);
}

TEST(ProceduralSkinning, BulkTransformsPoseJointsAndValidateAtomically) {
	Holder holder(threeJoints());
	SkeletalAnimationComponent& skeleton = *holder.skeleton;
	const float s = std::sqrt(0.5f);
	// Joint 1 moves to (5, 0, 0) and turns 90 degrees about Z; its child follows.
	skeleton.setJointLocalTransforms({1}, {5, 0, 0}, {0, 0, s, s});
	skeleton.process(0.0f);
	expectNear(skeleton.getJointWorldPosition(1), Vector3(5, 0, 0));
	expectNear(skeleton.getJointWorldPosition(2), Vector3(4, 0, 0));
	skeleton.setJointLocalTransforms({0}, {0, 0, 0}, {0, 0, 0, 1}, {2, 2, 2});
	skeleton.process(0.0f);
	EXPECT_NEAR(skeleton.getSkinningPalette()[0][0][0], 2.0f, kEps);

	// Bad input changes nothing, even for joints listed before the bad entry.
	EXPECT_THROW(skeleton.setJointLocalTransforms({0, 1}, {9, 9, 9, 1, 1, 1}, {0, 0, 0, 1}),
			std::invalid_argument);
	EXPECT_THROW(skeleton.setJointLocalTransforms({0, 7}, {9, 9, 9, 1, 1, 1},
						 {0, 0, 0, 1, 0, 0, 0, 1}),
			std::out_of_range);
	EXPECT_THROW(skeleton.setJointLocalTransforms({0, 1}, {9, 9, 9, 1, 1, 1},
						 {0, 0, 0, 1, 0, 0, 0, 0}),
			std::invalid_argument);
	skeleton.process(0.0f);
	expectNear(skeleton.getJointWorldPosition(0), Vector3(0, 0, 0));
	expectNear(skeleton.getJointWorldPosition(1), Vector3(5, 0, 0));
}

TEST(ProceduralSkinning, SkinnedMeshesCarrySkinAndJointRadii) {
	Holder holder(threeJoints());
	// Two vertices on joint 0, two split between joints 0 and 2 (weights normalized).
	auto mesh = quad(holder.skeleton, {0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0},
			{1, 0, 0, 0, 1, 0, 0, 0, 2, 2, 0, 0, 1, 3, 0, 0});
	ASSERT_TRUE(mesh);
	EXPECT_TRUE(mesh->isSkinned());
	ASSERT_EQ(mesh->getJointRadii().size(), 3u);
	EXPECT_GT(mesh->getJointRadii()[0], 0.0f);
	EXPECT_EQ(mesh->getJointRadii()[1], 0.0f);	// influences nothing
	EXPECT_GT(mesh->getJointRadii()[2], 0.0f);
}

TEST(ProceduralSkinning, SkinnedMeshesRejectBadSkins) {
	Holder holder(threeJoints());
	const std::vector<uint32_t> joints(16, 0);
	const std::vector<float> weights{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
	EXPECT_THROW(quad(nullptr, joints, weights), std::invalid_argument);
	EXPECT_THROW(quad(holder.skeleton, std::vector<uint32_t>(12, 0), weights),
			std::invalid_argument);
	std::vector<uint32_t> outside = joints;
	outside[5] = 3;
	EXPECT_THROW(quad(holder.skeleton, outside, weights), std::invalid_argument);
	std::vector<float> weightless = weights;
	weightless[4] = 0.0f;
	EXPECT_THROW(quad(holder.skeleton, joints, weightless), std::invalid_argument);
	std::vector<float> negative = weights;
	negative[1] = -0.5f;
	EXPECT_THROW(quad(holder.skeleton, joints, negative), std::invalid_argument);
}
