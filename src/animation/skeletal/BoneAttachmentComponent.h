#ifndef BIRD_ANIMATION_BONEATTACHMENTCOMPONENT_H
#define BIRD_ANIMATION_BONEATTACHMENTCOMPONENT_H

#include <cstdint>

#include "../../scene/components/Component.h"
#include "../../util/Constants.h"
#include "../../util/Math.h"

namespace bird {

class SkeletalAnimationComponent;

/**
 * Keeps its owner at a joint of another object's skeleton (weapons in hands,
 * hats on heads). The skeleton moves the owner right after it evaluates its
 * pose each frame, so the attachment never lags a frame behind, whatever the
 * process order of the two objects.
 *
 * Either side may be destroyed first: the attachment unregisters on deinit,
 * and a skeleton that goes away detaches its attachments, which then stay
 * where they were.
 */
class BoneAttachmentComponent : public Component {
   public:
	/**
	 * @param skeleton Skeleton to follow; must be non-null.
	 * @param joint Joint index from SkeletalAnimationComponent::findJoint.
	 * @param offsetPosition Offset from the joint, in joint space.
	 * @param offsetRotation Rotation applied after the joint's rotation.
	 * @throws std::invalid_argument when skeleton is null or the offset
	 *         rotation is non-finite or zero.
	 * @throws std::out_of_range for an invalid joint index.
	 */
	BoneAttachmentComponent(SkeletalAnimationComponent* skeleton, int32_t joint,
			const Vector3& offsetPosition, const Quaternion& offsetRotation);
	~BoneAttachmentComponent() override;

	/** Starts following the skeleton. */
	void init() override;
	/** Stops following the skeleton. */
	void deinit() override;

	/**
	 * Follows another joint of the same skeleton.
	 * @throws std::out_of_range for an invalid joint index.
	 * @throws std::logic_error after the skeleton was destroyed.
	 */
	void setJoint(int32_t joint);
	int32_t getJoint() const {
		return m_joint;
	}
	/**
	 * @throws std::invalid_argument for a non-finite position or a
	 *         non-finite or zero rotation.
	 */
	void setOffset(const Vector3& offsetPosition, const Quaternion& offsetRotation);
	/** @return False once the followed skeleton has been destroyed. */
	bool isAttached() const {
		return m_skeleton != nullptr;
	}

	/** Moves the owner to the joint; called by the skeleton. */
	BIRD_NO_EXPORT void applyJointMatrix(const Matrix4& joint, const WorldVector3& origin);
	/** Called by a skeleton that is going away. */
	BIRD_NO_EXPORT void onSkeletonDetached() {
		m_skeleton = nullptr;
		m_registered = false;
	}

   private:
	SkeletalAnimationComponent* m_skeleton;
	int32_t m_joint;
	Matrix4 m_offset{1.0f};
	bool m_registered = false;
};

}  // namespace bird

#endif	// BIRD_ANIMATION_BONEATTACHMENTCOMPONENT_H
