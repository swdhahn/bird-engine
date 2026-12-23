#include "BoneAttachmentComponent.h"

#include <cmath>
#include <stdexcept>

#include "../../scene/WorldObject.h"
#include "SkeletalAnimationComponent.h"
#include "SkeletalPoseMath.h"

namespace bird {
namespace {

Matrix4 composeOffset(const Vector3& position, const Quaternion& rotation) {
	if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
		throw std::invalid_argument("BoneAttachmentComponent: offset position must be finite");
	}
	return glm::translate(Matrix4(1.0f), position) *
		   glm::toMat4(requireUnitRotation(rotation, "BoneAttachmentComponent"));
}

}  // namespace

BoneAttachmentComponent::BoneAttachmentComponent(SkeletalAnimationComponent* skeleton,
		int32_t joint, const Vector3& offsetPosition, const Quaternion& offsetRotation)
	: m_skeleton(skeleton), m_joint(joint) {
	if (skeleton == nullptr) {
		throw std::invalid_argument("BoneAttachmentComponent: skeleton must not be null");
	}
	skeleton->getJointParent(joint);  // validates the index
	m_offset = composeOffset(offsetPosition, offsetRotation);
}

BoneAttachmentComponent::~BoneAttachmentComponent() {
	if (m_registered && m_skeleton) m_skeleton->unregisterAttachment(this);
}

void BoneAttachmentComponent::init() {
	if (!m_registered && m_skeleton) {
		m_skeleton->registerAttachment(this);
		m_registered = true;
	}
}

void BoneAttachmentComponent::deinit() {
	if (m_registered && m_skeleton) m_skeleton->unregisterAttachment(this);
	m_registered = false;
}

void BoneAttachmentComponent::setJoint(int32_t joint) {
	if (!m_skeleton) {
		throw std::logic_error("BoneAttachmentComponent::setJoint: skeleton was destroyed");
	}
	m_skeleton->getJointParent(joint);	// validates the index
	m_joint = joint;
}

void BoneAttachmentComponent::setOffset(
		const Vector3& offsetPosition, const Quaternion& offsetRotation) {
	m_offset = composeOffset(offsetPosition, offsetRotation);
}

void BoneAttachmentComponent::applyJointMatrix(const Matrix4& joint, const WorldVector3& origin) {
	WorldObject* owner = world_object();
	if (owner == nullptr) return;
	const Matrix4 target = joint * m_offset;
	const WorldVector3 position = origin + Vector3(target[3]);
	const Quaternion rotation = rotationOf(target);
	// Rendering composes T(world + local) * R(world * local), so the owner's
	// own local offsets are compensated to land exactly on the target.
	owner->setWorldPosition(position - owner->getLocalPosition());
	owner->setWorldRotation(glm::normalize(rotation * glm::inverse(owner->getLocalRotation())));
}

}  // namespace bird
