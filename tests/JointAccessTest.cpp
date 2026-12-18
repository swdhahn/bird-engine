#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#include "animation/skeletal/BoneAttachmentComponent.h"
#include "animation/skeletal/SkeletalAnimationComponent.h"
#include "animation/skeletal/SkeletalAsset.h"
#include "animation/skeletal/SkeletalPoseMath.h"
#include "animation/skeletal/Skeleton.h"
#include "scene/Scene.h"
#include "scene/WorldObject.h"

using namespace bird;

namespace {

constexpr float kEps = 1e-4f;

/** Root at the origin with a child one unit up (a two-bone arm). */
std::shared_ptr<const SkeletalAsset> makeArmAsset() {
	auto skeleton = std::make_shared<Skeleton>();
	skeleton->addJoint("root", -1, Matrix4(1.0f), JointTransform{});
	JointTransform tip;
	tip.translation = Vector3(0, 1, 0);
	skeleton->addJoint("tip", 0, glm::translate(Matrix4(1.0f), Vector3(0, -1, 0)), tip);
	auto asset = std::make_shared<SkeletalAsset>();
	asset->skeleton = skeleton;
	return asset;
}

Quaternion aboutZ(float degrees) {
	return glm::angleAxis(glm::radians(degrees), Vector3(0, 0, 1));
}

void expectNear(const Vector3& actual, const Vector3& expected) {
	EXPECT_NEAR(actual.x, expected.x, kEps);
	EXPECT_NEAR(actual.y, expected.y, kEps);
	EXPECT_NEAR(actual.z, expected.z, kEps);
}

void expectSameRotation(const Quaternion& actual, const Quaternion& expected) {
	EXPECT_NEAR(std::abs(glm::dot(actual, expected)), 1.0f, kEps);
}

/** A live scene holding one animated character at x = 5. */
struct Rig {
	Scene root;
	WorldObject* character = nullptr;
	SkeletalAnimationComponent* skeleton = nullptr;

	Rig() {
		root.init(nullptr);
		auto object = std::make_unique<WorldObject>();
		object->setWorldPosition(Vector3(5, 0, 0));
		auto component = std::make_unique<SkeletalAnimationComponent>(makeArmAsset());
		skeleton = component.get();
		object->addComponent(std::move(component));
		character = object.get();
		root.addChild(std::move(object));
		skeleton->process(0.0f);
	}
};

}  // namespace

TEST(JointAccess, SkeletonQueriesAndRestPose) {
	Rig rig;
	SkeletalAnimationComponent& s = *rig.skeleton;
	EXPECT_EQ(s.getJointCount(), 2);
	EXPECT_EQ(s.getJointName(1), "tip");
	EXPECT_EQ(s.getJointParent(0), -1);
	EXPECT_EQ(s.getJointParent(1), 0);
	expectNear(s.getJointRestPosition(1), Vector3(0, 1, 0));
	expectSameRotation(s.getJointRestRotation(1), Quaternion(1, 0, 0, 0));
	EXPECT_THROW(s.getJointName(2), std::out_of_range);
	EXPECT_THROW(s.getJointRestPosition(-1), std::out_of_range);
}

TEST(JointAccess, WorldReadsIncludeTheOwnerTransform) {
	Rig rig;
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(5, 1, 0));
	rig.character->setWorldRotation(aboutZ(90));
	rig.character->setScale(Vector3(2.0f));
	// Built fresh, so an owner change shows without another update.
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(3, 0, 0));
	const Quaternion rotation = rig.skeleton->getJointWorldRotation(1);
	EXPECT_NEAR(glm::length(rotation), 1.0f, kEps);	 // scale removed
	expectSameRotation(rotation, aboutZ(90));
}

TEST(JointAccess, RotationOverrideAppliesOnTheNextUpdateAndClears) {
	Rig rig;
	rig.skeleton->setJointLocalRotation(0, aboutZ(90) * 3.0f);	// normalized
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(5, 1, 0));
	rig.skeleton->process(0.0f);
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(4, 0, 0));
	EXPECT_TRUE(rig.skeleton->hasJointOverride(0));

	rig.skeleton->setJointOverrideWeight(0, 0.5f);
	rig.skeleton->process(0.0f);
	const float half = std::sqrt(0.5f);
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(5 - half, half, 0));

	EXPECT_TRUE(rig.skeleton->clearJointOverride(0));
	EXPECT_FALSE(rig.skeleton->clearJointOverride(0));
	rig.skeleton->process(0.0f);
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(5, 1, 0));
}

TEST(JointAccess, PositionAndScaleOverridesKeepOtherChannelsAnimated) {
	Rig rig;
	rig.skeleton->setJointLocalPosition(1, Vector3(0, 3, 0));
	rig.skeleton->setJointLocalRotation(0, aboutZ(90));
	rig.skeleton->process(0.0f);
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(2, 0, 0));
	rig.skeleton->setJointLocalScale(0, Vector3(2.0f));
	rig.skeleton->process(0.0f);
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(-1, 0, 0));
	rig.skeleton->clearJointOverrides();
	rig.skeleton->process(0.0f);
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(5, 1, 0));
}

TEST(JointAccess, BulkRotationsMatchSingleCallsAndValidate) {
	Rig rig;
	const Quaternion q = aboutZ(90);
	rig.skeleton->setJointLocalRotations({0}, {q.x, q.y, q.z, q.w});
	rig.skeleton->process(0.0f);
	expectNear(rig.skeleton->getJointWorldPosition(1), Vector3(4, 0, 0));

	EXPECT_THROW(rig.skeleton->setJointLocalRotations({0, 1}, {0, 0, 0, 1}), std::invalid_argument);
	EXPECT_THROW(rig.skeleton->setJointLocalRotations({7}, {0, 0, 0, 1}), std::out_of_range);
	EXPECT_THROW(rig.skeleton->setJointLocalRotations({0}, {0, 0, 0, 0}), std::invalid_argument);
}

TEST(JointAccess, OverridesRejectBadInput) {
	Rig rig;
	const float nan = std::numeric_limits<float>::quiet_NaN();
	EXPECT_THROW(rig.skeleton->setJointLocalPosition(2, Vector3(0)), std::out_of_range);
	EXPECT_THROW(rig.skeleton->setJointLocalPosition(0, Vector3(nan)), std::invalid_argument);
	EXPECT_THROW(rig.skeleton->setJointLocalScale(0, Vector3(0, nan, 0)), std::invalid_argument);
	EXPECT_THROW(rig.skeleton->setJointOverrideWeight(0, 0.5f),
			std::out_of_range);	 // no override yet
	rig.skeleton->setJointLocalRotation(0, aboutZ(10));
	EXPECT_THROW(rig.skeleton->setJointOverrideWeight(0, 1.5f), std::invalid_argument);
	EXPECT_THROW(rig.skeleton->setJointOverrideWeight(0, nan), std::invalid_argument);
}

TEST(JointAccess, WorldReadFailsWithoutAnOwner) {
	SkeletalAnimationComponent detached(makeArmAsset());
	detached.process(0.0f);
	EXPECT_THROW(detached.getJointWorldPosition(0), std::logic_error);
}

TEST(JointAccess, AttachmentFollowsTheJointInTheSameFrame) {
	Rig rig;
	auto sword = std::make_unique<WorldObject>();
	sword->setLocalPosition(Vector3(0, 0, 1));	// compensated by the attachment
	WorldObject* swordPtr = sword.get();
	auto attachment = std::make_unique<BoneAttachmentComponent>(
			rig.skeleton, 1, Vector3(0, 0.5f, 0), aboutZ(0));
	BoneAttachmentComponent* attachmentPtr = attachment.get();
	sword->addComponent(std::move(attachment));
	rig.root.addChild(std::move(sword));

	rig.skeleton->setJointLocalRotation(0, aboutZ(90));
	rig.character->translate(Vector3(0, 10, 0));
	rig.skeleton->process(0.0f);
	const Matrix4 rendered = createTransformMatrix(swordPtr);
	expectNear(Vector3(rendered[3]), Vector3(3.5f, 10, 0));
	expectSameRotation(rotationOf(rendered), aboutZ(90));

	attachmentPtr->setOffset(Vector3(0), aboutZ(-90));
	rig.skeleton->process(0.0f);
	expectSameRotation(rotationOf(createTransformMatrix(swordPtr)), Quaternion(1, 0, 0, 0));
	EXPECT_THROW(attachmentPtr->setJoint(5), std::out_of_range);
}

TEST(JointAccess, AttachmentSurvivesEitherSideBeingDestroyedFirst) {
	Rig rig;
	auto makeAttached = [&]() {
		auto object = std::make_unique<WorldObject>();
		auto attachment = std::make_unique<BoneAttachmentComponent>(
				rig.skeleton, 0, Vector3(0), Quaternion(1, 0, 0, 0));
		BoneAttachmentComponent* ptr = attachment.get();
		object->addComponent(std::move(attachment));
		WorldObject* objectPtr = object.get();
		rig.root.addChild(std::move(object));
		return std::make_pair(objectPtr, ptr);
	};

	auto [first, firstAttachment] = makeAttached();
	rig.root.removeChild(first);  // attachment goes first
	rig.skeleton->process(0.0f);  // must not touch the freed attachment

	auto [second, secondAttachment] = makeAttached();
	EXPECT_TRUE(secondAttachment->isAttached());
	rig.root.removeChild(rig.character);  // skeleton goes first
	EXPECT_FALSE(secondAttachment->isAttached());
	EXPECT_THROW(secondAttachment->setJoint(0), std::logic_error);
	EXPECT_THROW(BoneAttachmentComponent(nullptr, 0, Vector3(0), Quaternion(1, 0, 0, 0)),
			std::invalid_argument);
}
