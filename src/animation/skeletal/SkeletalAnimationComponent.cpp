#include "SkeletalAnimationComponent.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

#include "../../Application.h"
#include "../../scene/WorldObject.h"
#include "BoneAttachmentComponent.h"
#include "SkeletalAsset.h"
#include "SkeletalPoseMath.h"
#include "Skeleton.h"

namespace bird {

namespace {

std::shared_ptr<const SkeletalAsset> loadFromResources(
	const std::string& modelPath) {
	if (!RESOURCE_MANAGER) {
		throw std::runtime_error(
			"SkeletalAnimationComponent: RESOURCE_MANAGER is null");
	}
	auto asset = RESOURCE_MANAGER->loadSkeletalAsset(modelPath);
	if (!asset) {
		throw std::runtime_error("SkeletalAnimationComponent: '" + modelPath +
								 "' has no baked skeleton (.skel.bird)");
	}
	return asset;
}

}  // namespace

std::shared_ptr<const SkeletalAsset> SkeletalAnimationComponent::requireAsset(
	std::shared_ptr<const SkeletalAsset> asset) {
	if (!asset || !asset->skeleton) {
		throw std::invalid_argument(
			"SkeletalAnimationComponent: asset or skeleton is null");
	}
	return asset;
}

SkeletalAnimationComponent::SkeletalAnimationComponent(
	const std::string& modelPath)
	: SkeletalAnimationComponent(loadFromResources(modelPath)) {
	m_modelPath = modelPath;
}

namespace {

/** A procedural asset: the skeleton described by the arrays, no clips or skins. */
std::shared_ptr<const SkeletalAsset> proceduralAsset(const std::vector<std::string>& names,
		const std::vector<uint32_t>& parents, const std::vector<float>& positions,
		const std::vector<float>& rotations) {
	const size_t count = names.size();
	if (count == 0) {
		throw std::invalid_argument("SkeletalAnimationComponent: a skeleton needs joints");
	}
	if (parents.size() != count || positions.size() != count * 3 ||
			rotations.size() != count * 4) {
		throw std::invalid_argument(
				"SkeletalAnimationComponent: expected " + std::to_string(count) +
				" parents, " + std::to_string(count * 3) + " position floats and " +
				std::to_string(count * 4) + " rotation floats");
	}
	for (float value : positions) {
		if (!std::isfinite(value)) {
			throw std::invalid_argument("SkeletalAnimationComponent: non-finite rest position");
		}
	}
	auto skeleton = std::make_shared<Skeleton>();
	std::vector<Matrix4> model(count);
	for (size_t i = 0; i < count; i++) {
		const float* q = &rotations[i * 4];
		const Quaternion raw(q[3], q[0], q[1], q[2]);  // glm takes w first
		const float length = glm::length(raw);
		if (!std::isfinite(length) || length < 1e-8f) {
			throw std::invalid_argument(
					"SkeletalAnimationComponent: rest rotation of joint " + std::to_string(i) +
					" is zero or not finite");
		}
		JointTransform rest;
		rest.translation = Vector3(positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2]);
		rest.rotation = raw / length;
		const int32_t parent = parents[i] == SkeletalAnimationComponent::kRootParent
									   ? -1
									   : static_cast<int32_t>(std::min<uint32_t>(parents[i], 0x7FFFFFFFu));
		if (parent >= static_cast<int32_t>(i)) {
			throw std::invalid_argument("SkeletalAnimationComponent: joint " + std::to_string(i) +
										" must be parented to an earlier joint or -1");
		}
		// The bind pose is the rest pose: inverseBind undoes the joint's rest model transform.
		model[i] = parent < 0 ? rest.toMatrix() : model[parent] * rest.toMatrix();
		skeleton->addJoint(names[i], parent, glm::inverse(model[i]), rest);
	}
	auto asset = std::make_shared<SkeletalAsset>();
	asset->skeleton = std::move(skeleton);
	return asset;
}

}  // namespace

SkeletalAnimationComponent::SkeletalAnimationComponent(const std::vector<std::string>& jointNames,
		const std::vector<uint32_t>& parents, const std::vector<float>& restPositions,
		const std::vector<float>& restRotations)
	: SkeletalAnimationComponent(
			  proceduralAsset(jointNames, parents, restPositions, restRotations)) {}

SkeletalAnimationComponent::SkeletalAnimationComponent(
	std::shared_ptr<const SkeletalAsset> asset)
	: m_asset(requireAsset(std::move(asset))), m_animator(m_asset->skeleton) {}

void SkeletalAnimationComponent::process(float delta) {
	m_animator.update(delta);
	if (m_autoApplyRootMotion) {
		applyRootMotionToOwner();
	}
	// After root motion moved the owner, so attachments see its final pose.
	updateAttachments();
	if (m_debugDraw && APPLICATION && APPLICATION->getGraphicsPipeline()) {
		debugDraw(APPLICATION->getGraphicsPipeline()->getDebugDraw());
	}
}

bool SkeletalAnimationComponent::play(const std::string& clipName,
									  LoopMode loop) {
	auto clip = m_asset->findClip(clipName);
	if (!clip) return false;
	m_animator.play(std::move(clip), loop);
	return true;
}

bool SkeletalAnimationComponent::crossFade(const std::string& clipName,
										   float fadeSeconds, LoopMode loop) {
	auto clip = m_asset->findClip(clipName);
	if (!clip) return false;
	m_animator.crossFade(std::move(clip), fadeSeconds, loop);
	return true;
}

void SkeletalAnimationComponent::stop() {
	m_animator.stop();
}

void SkeletalAnimationComponent::pause() {
	m_animator.pause();
}

void SkeletalAnimationComponent::resume() {
	m_animator.resume();
}

void SkeletalAnimationComponent::setSpeed(float speed) {
	m_animator.setSpeed(speed);
}

void SkeletalAnimationComponent::setOnFinished(std::function<void()> callback) {
	m_animator.setOnFinished(std::move(callback));
}

bool SkeletalAnimationComponent::isPlaying() const {
	return m_animator.isPlaying();
}

std::string SkeletalAnimationComponent::getCurrentClipName() const {
	const SkeletalClip* clip = m_animator.getCurrentClip();
	return clip ? clip->getName() : std::string();
}

std::vector<std::string> SkeletalAnimationComponent::getClipNames() const {
	std::vector<std::string> names;
	names.reserve(m_asset->clips.size());
	for (const auto& clip : m_asset->clips) names.push_back(clip->getName());
	return names;
}

int32_t SkeletalAnimationComponent::findJoint(const std::string& name) const {
	return m_asset->skeleton->findJoint(name);
}

Matrix4 SkeletalAnimationComponent::getJointModelMatrix(int32_t joint) const {
	return m_animator.getJointModelMatrix(joint);
}

int32_t SkeletalAnimationComponent::getJointCount() const {
	return m_asset->skeleton->getJointCount();
}

std::string SkeletalAnimationComponent::getJointName(int32_t joint) const {
	return m_asset->skeleton->getJointName(joint);
}

int32_t SkeletalAnimationComponent::getJointParent(int32_t joint) const {
	return m_asset->skeleton->getParent(joint);
}

Vector3 SkeletalAnimationComponent::getJointRestPosition(int32_t joint) const {
	getJointParent(joint);	// validates the index
	return m_asset->skeleton->getRestPose().joints[static_cast<size_t>(joint)].translation;
}

Quaternion SkeletalAnimationComponent::getJointRestRotation(int32_t joint) const {
	getJointParent(joint);	// validates the index
	return m_asset->skeleton->getRestPose().joints[static_cast<size_t>(joint)].rotation;
}

void SkeletalAnimationComponent::setJointLocalRotation(int32_t joint, const Quaternion& rotation) {
	m_animator.setJointOverrideRotation(joint, rotation);
}

void SkeletalAnimationComponent::setJointLocalPosition(int32_t joint, const Vector3& position) {
	m_animator.setJointOverrideTranslation(joint, position);
}

void SkeletalAnimationComponent::setJointLocalScale(int32_t joint, const Vector3& scale) {
	m_animator.setJointOverrideScale(joint, scale);
}

void SkeletalAnimationComponent::setJointLocalRotations(
		const std::vector<uint32_t>& joints, const std::vector<float>& rotationsXyzw) {
	if (rotationsXyzw.size() != joints.size() * 4) {
		throw std::invalid_argument(
				"setJointLocalRotations: expected " + std::to_string(joints.size() * 4) +
				" floats (xyzw per joint), got " + std::to_string(rotationsXyzw.size()));
	}
	for (size_t i = 0; i < joints.size(); i++) {
		const float* q = &rotationsXyzw[i * 4];
		// glm::quat's constructor takes w first.
		m_animator.setJointOverrideRotation(
				static_cast<int32_t>(joints[i]), Quaternion(q[3], q[0], q[1], q[2]));
	}
}

void SkeletalAnimationComponent::setJointLocalTransforms(const std::vector<uint32_t>& joints,
		const std::vector<float>& positionsXyz, const std::vector<float>& rotationsXyzw,
		const std::vector<float>& scalesXyz) {
	const size_t count = joints.size();
	if (positionsXyz.size() != count * 3 || rotationsXyzw.size() != count * 4 ||
			(!scalesXyz.empty() && scalesXyz.size() != count * 3)) {
		throw std::invalid_argument("setJointLocalTransforms: expected " +
									std::to_string(count * 3) + " position, " +
									std::to_string(count * 4) + " rotation and 0 or " +
									std::to_string(count * 3) + " scale floats");
	}
	// Validate everything first, so a bad entry changes nothing.
	const int32_t jointCount = m_asset->skeleton->getJointCount();
	auto finite = [](const std::vector<float>& values) {
		return std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); });
	};
	if (!finite(positionsXyz) || !finite(rotationsXyzw) || !finite(scalesXyz)) {
		throw std::invalid_argument("setJointLocalTransforms: non-finite value");
	}
	for (size_t i = 0; i < count; i++) {
		if (joints[i] >= static_cast<uint32_t>(jointCount)) {
			throw std::out_of_range(
					"setJointLocalTransforms: joint " + std::to_string(joints[i]) + " out of range");
		}
		const float* q = &rotationsXyzw[i * 4];
		if (q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3] < 1e-16f) {
			throw std::invalid_argument("setJointLocalTransforms: zero rotation");
		}
	}
	for (size_t i = 0; i < count; i++) {
		const int32_t joint = static_cast<int32_t>(joints[i]);
		const float* p = &positionsXyz[i * 3];
		const float* q = &rotationsXyzw[i * 4];
		m_animator.setJointOverrideTranslation(joint, Vector3(p[0], p[1], p[2]));
		m_animator.setJointOverrideRotation(joint, Quaternion(q[3], q[0], q[1], q[2]));
		if (!scalesXyz.empty()) {
			const float* sc = &scalesXyz[i * 3];
			m_animator.setJointOverrideScale(joint, Vector3(sc[0], sc[1], sc[2]));
		}
	}
}

void SkeletalAnimationComponent::setJointOverrideWeight(int32_t joint, float weight) {
	m_animator.setJointOverrideWeight(joint, weight);
}

bool SkeletalAnimationComponent::hasJointOverride(int32_t joint) const {
	return m_animator.hasJointOverride(joint);
}

bool SkeletalAnimationComponent::clearJointOverride(int32_t joint) {
	return m_animator.clearJointOverride(joint);
}

void SkeletalAnimationComponent::clearJointOverrides() {
	m_animator.clearJointOverrides();
}

Matrix4 SkeletalAnimationComponent::getJointWorldMatrix(int32_t joint) const {
	const Matrix4 model = m_animator.getJointModelMatrix(joint);
	// world_object() is non-const; the owner is only read here.
	WorldObject* owner = const_cast<SkeletalAnimationComponent*>(this)->world_object();
	if (owner == nullptr) {
		throw std::logic_error("getJointWorldMatrix: component is not attached to an object");
	}
	// Built fresh: the cached matrix may lag a transform change this frame.
	return createTransformMatrix(owner) * model;
}

WorldVector3 SkeletalAnimationComponent::getJointWorldPosition(int32_t joint) const {
	const Matrix4 model = m_animator.getJointModelMatrix(joint);
	WorldObject* owner = const_cast<SkeletalAnimationComponent*>(this)->world_object();
	if (owner == nullptr) {
		throw std::logic_error("getJointWorldPosition: component is not attached to an object");
	}
	// Relative to the owner, which keeps full precision anywhere in the world.
	const WorldVector3 origin = owner->getWorldPosition();
	return origin + Vector3((createTransformMatrix(owner, origin) * model)[3]);
}

Quaternion SkeletalAnimationComponent::getJointWorldRotation(int32_t joint) const {
	return rotationOf(getJointWorldMatrix(joint));
}

SkeletalAnimationComponent::~SkeletalAnimationComponent() {
	detachAllAttachments();
}

void SkeletalAnimationComponent::deinit() {
	detachAllAttachments();
}

void SkeletalAnimationComponent::registerAttachment(BoneAttachmentComponent* attachment) {
	m_attachments.push_back(attachment);
}

void SkeletalAnimationComponent::unregisterAttachment(BoneAttachmentComponent* attachment) {
	m_attachments.erase(std::remove(m_attachments.begin(), m_attachments.end(), attachment),
			m_attachments.end());
}

void SkeletalAnimationComponent::updateAttachments() {
	if (m_attachments.empty()) return;
	WorldObject* owner = world_object();
	if (owner == nullptr) return;
	const WorldVector3 origin = owner->getWorldPosition();
	const Matrix4 ownerModel = createTransformMatrix(owner, origin);
	for (BoneAttachmentComponent* attachment : m_attachments) {
		attachment->applyJointMatrix(
				ownerModel * m_animator.getJointModelMatrix(attachment->getJoint()), origin);
	}
}

void SkeletalAnimationComponent::detachAllAttachments() {
	for (BoneAttachmentComponent* attachment : m_attachments) {
		attachment->onSkeletonDetached();
	}
	m_attachments.clear();
}

void SkeletalAnimationComponent::setFloat(const std::string& name,
										  float value) {
	m_animator.getParameters().setFloat(name, value);
}

float SkeletalAnimationComponent::getFloat(const std::string& name,
										   float defaultValue) const {
	return m_animator.getParameters().getFloat(name, defaultValue);
}

void SkeletalAnimationComponent::setBool(const std::string& name, bool value) {
	m_animator.getParameters().setBool(name, value);
}

bool SkeletalAnimationComponent::getBool(const std::string& name,
										 bool defaultValue) const {
	return m_animator.getParameters().getBool(name, defaultValue);
}

void SkeletalAnimationComponent::setInt(const std::string& name,
										int32_t value) {
	m_animator.getParameters().setInt(name, value);
}

int32_t SkeletalAnimationComponent::getInt(const std::string& name,
										   int32_t defaultValue) const {
	return m_animator.getParameters().getInt(name, defaultValue);
}

void SkeletalAnimationComponent::setTrigger(const std::string& name) {
	m_animator.getParameters().setTrigger(name);
}

void SkeletalAnimationComponent::resetTrigger(const std::string& name) {
	m_animator.getParameters().resetTrigger(name);
}

bool SkeletalAnimationComponent::isTriggerSet(const std::string& name) const {
	return m_animator.getParameters().isTriggerSet(name);
}

void SkeletalAnimationComponent::setRootNode(
	std::shared_ptr<PoseNode> rootNode) {
	m_animator.setRootNode(std::move(rootNode));
}

size_t SkeletalAnimationComponent::addLayer(AnimationLayer layer) {
	return m_animator.addLayer(std::move(layer));
}

void SkeletalAnimationComponent::setLayerWeight(const std::string& name,
												float weight) {
	m_animator.setLayerWeight(name, weight);
}

bool SkeletalAnimationComponent::removeLayer(const std::string& name) {
	return m_animator.removeLayer(name);
}

void SkeletalAnimationComponent::clearLayers() {
	m_animator.clearLayers();
}

void SkeletalAnimationComponent::setOnNotify(AnimationNotifyCallback callback) {
	m_animator.setOnNotify(std::move(callback));
}

bool SkeletalAnimationComponent::addClipNotify(const std::string& clipName,
											   float time,
											   const std::string& eventName,
											   const std::string& payload) {
	auto clip = m_asset->findClip(clipName);
	if (!clip) return false;
	clip->addNotify(time, eventName, payload);
	return true;
}

void SkeletalAnimationComponent::setRootMotionEnabled(bool enabled,
													  int32_t rootJoint) {
	RootMotionConfig cfg = m_animator.getRootMotionConfig();
	cfg.enabled = enabled;
	cfg.rootJoint = rootJoint;
	m_animator.setRootMotionConfig(cfg);
}

void SkeletalAnimationComponent::setRootMotionConfig(
	const RootMotionConfig& config) {
	m_animator.setRootMotionConfig(config);
}

const RootMotionConfig& SkeletalAnimationComponent::getRootMotionConfig()
	const {
	return m_animator.getRootMotionConfig();
}

const RootMotionDelta& SkeletalAnimationComponent::getRootMotionDelta() const {
	return m_animator.getRootMotionDelta();
}

Vector3 SkeletalAnimationComponent::getRootMotionTranslation() const {
	return m_animator.getRootMotionDelta().translation;
}

void SkeletalAnimationComponent::applyRootMotionToOwner() {
	WorldObject* owner = world_object();
	if (!owner) return;
	const RootMotionDelta& delta = m_animator.getRootMotionDelta();
	const Vector3 worldDelta =
		owner->getWorldRotation() * (delta.translation * owner->getScale());
	if (glm::dot(worldDelta, worldDelta) > 1e-12f) {
		owner->translate(worldDelta);
	}
	if (m_animator.getRootMotionConfig().extractRotationY) {
		owner->setWorldRotation(
			glm::normalize(delta.rotation * owner->getWorldRotation()));
	}
}

void SkeletalAnimationComponent::addIKConstraint(
	const TwoBoneIKConstraint& constraint) {
	m_animator.addIKConstraint(constraint);
}

void SkeletalAnimationComponent::setIKTarget(const std::string& name,
											 const Vector3& targetPosition,
											 float weight) {
	m_animator.setIKTarget(name, targetPosition, weight);
}

void SkeletalAnimationComponent::setIKPole(const std::string& name,
										   const Vector3& polePosition) {
	m_animator.setIKPole(name, polePosition);
}

void SkeletalAnimationComponent::setIKEnabled(const std::string& name,
											  bool enabled) {
	m_animator.setIKEnabled(name, enabled);
}

bool SkeletalAnimationComponent::removeIKConstraint(const std::string& name) {
	return m_animator.removeIKConstraint(name);
}

void SkeletalAnimationComponent::clearIKConstraints() {
	m_animator.clearIKConstraints();
}

void SkeletalAnimationComponent::debugDraw(DebugDrawList& draw) const {
	const WorldObject* owner = m_object;
	const Matrix4 worldTransform = owner ? owner->getRenderMatrix(draw.getOrigin()) : Matrix4(1.0f);
	m_animator.debugDraw(draw, worldTransform, m_debugSettings);
}

}  // namespace bird
