#include "NetworkAnimationComponent.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

#include "../../animation/skeletal/SkeletalAnimationComponent.h"
#include "../../animation/skeletal/SkeletalAsset.h"
#include "../../animation/skeletal/SkeletalClip.h"
#include "../../scene/WorldObject.h"
#include "Limits.h"
#include "NetworkIdentityComponent.h"

namespace bird {
namespace {

constexpr size_t kMaxShared = 64;
constexpr size_t kMaxClips = 0xFFFE;
/** Changes that may wait for their moment; beyond that the oldest comes early. */
constexpr size_t kMaxUpcoming = 16;
/** Seconds by which the host's clip may stray before clients hear of it. */
constexpr double kSendTolerance = 0.05;
/** Beyond this many seconds a client jumps instead of running faster or slower. */
constexpr double kJumpSeconds = 0.25;
constexpr double kMaxRateChange = 0.1;
/** A machine that has just arrived still measures the host's clock; it jumps more readily. */
constexpr float kSettlingSeconds = 2.0f;
constexpr double kSettlingJumpSeconds = 0.02;

/** Wraps or clamps a phase that ran on freely into one the clock can have. */
double foldPhase(double phase, double duration, LoopMode loop) {
	if (duration <= 0.0 || !std::isfinite(phase)) return 0.0;
	if (loop == LoopMode::Once) return std::clamp(phase, 0.0, duration);
	const double period = loop == LoopMode::PingPong ? 2.0 * duration : duration;
	const double rest = std::fmod(phase, period);
	return rest < 0.0 ? rest + period : rest;
}

/** The shortest way from one phase to another. */
double phaseError(double from, double to, double duration, LoopMode loop) {
	const double difference = to - from;
	if (loop == LoopMode::Once || duration <= 0.0) return difference;
	return std::remainder(difference, loop == LoopMode::PingPong ? 2.0 * duration : duration);
}

}  // namespace

NetworkAnimationComponent::NetworkAnimationComponent() {
	auto codec = std::make_shared<NetFieldCodec>();
	// Clip, start, loop mode, speed, phase, anchor (two words), fade.
	codec->bits = {16, 8, 2, 32, 32, 32, 32, 32};
	codec->capture = [](const Component& component, uint32_t* words) {
		return static_cast<const NetworkAnimationComponent&>(component).capturePlayback(words);
	};
	codec->apply = [](Component& component, const uint32_t* words) {
		return static_cast<NetworkAnimationComponent&>(component).receivePlayback(words);
	};
	m_fields.push_back({"playback", std::move(codec)});
}

void NetworkAnimationComponent::shareFloat(const std::string& name) {
	share(Kind::Float, name);
}

void NetworkAnimationComponent::shareBool(const std::string& name) {
	share(Kind::Bool, name);
}

void NetworkAnimationComponent::shareInt(const std::string& name) {
	share(Kind::Int, name);
}

void NetworkAnimationComponent::shareTrigger(const std::string& name) {
	share(Kind::Trigger, name);
}

void NetworkAnimationComponent::shareLayerWeight(const std::string& name) {
	share(Kind::LayerWeight, name);
}

void NetworkAnimationComponent::share(Kind kind, const std::string& name) {
	if (name.empty()) throw std::invalid_argument("NetworkAnimationComponent: the name is empty");
	if (static_cast<uint8_t>(kind) > static_cast<uint8_t>(Kind::LayerWeight)) {
		throw std::invalid_argument("NetworkAnimationComponent: unknown kind of shared value");
	}
	WorldObject* object = world_object();
	if (object != nullptr && NetworkIdentityComponent::find(*object) != nullptr) {
		throw std::logic_error(
				"NetworkAnimationComponent: declare '" + name + "' before the object is spawned");
	}
	// Parameters share one set of names; layers have their own.
	for (const Shared& shared : m_shared) {
		if (shared.name == name &&
				(shared.kind == Kind::LayerWeight) == (kind == Kind::LayerWeight)) {
			throw std::invalid_argument(
					"NetworkAnimationComponent: '" + name + "' is shared already");
		}
	}
	if (m_shared.size() == kMaxShared) {
		throw std::length_error("NetworkAnimationComponent: at most 64 names can be shared");
	}
	const size_t index = m_shared.size();
	auto codec = std::make_shared<NetFieldCodec>();
	codec->bits = {static_cast<uint8_t>(kind == Kind::Bool ? 1 : kind == Kind::Trigger ? 8 : 32)};
	codec->capture = [index](const Component& component, uint32_t* words) {
		words[0] = static_cast<const NetworkAnimationComponent&>(component).readShared(index);
		return true;
	};
	codec->apply = [index](Component& component, const uint32_t* words) {
		return static_cast<NetworkAnimationComponent&>(component).receiveShared(index, words[0]);
	};
	m_shared.push_back({kind, name});
	m_fields.push_back({std::to_string(static_cast<int>(kind)) + name, std::move(codec)});
}

WorldObject* NetworkAnimationComponent::owner() const {
	// Component offers no const access to its object.
	return const_cast<NetworkAnimationComponent*>(this)->world_object();
}

SkeletalAnimationComponent* NetworkAnimationComponent::findAnimation() const {
	WorldObject* object = owner();
	if (object == nullptr) return nullptr;
	for (const auto& component : object->getComponents()) {
		if (auto* found = dynamic_cast<SkeletalAnimationComponent*>(component.get())) return found;
	}
	return nullptr;
}

const std::vector<std::string>& NetworkAnimationComponent::clipNames(
		const SkeletalAnimationComponent& animation) const {
	if (m_clipSource != animation.getAsset().get()) {
		m_clipSource = animation.getAsset().get();
		m_clipNames = animation.getClipNames();
		std::sort(m_clipNames.begin(), m_clipNames.end());
		if (m_clipNames.size() > kMaxClips) m_clipNames.resize(kMaxClips);
	}
	return m_clipNames;
}

// ---- Host -------------------------------------------------------------------

uint32_t NetworkAnimationComponent::readShared(size_t index) const {
	const Shared& shared = m_shared[index];
	const SkeletalAnimationComponent* animation = findAnimation();
	if (animation == nullptr) return 0;
	const AnimationParameters& parameters = animation->getParameters();
	uint32_t word = 0;
	switch (shared.kind) {
		case Kind::Float:
			net::packFloat(parameters.getFloat(shared.name), word);
			break;
		case Kind::Bool:
			word = parameters.getBool(shared.name) ? 1 : 0;
			break;
		case Kind::Int:
			word = static_cast<uint32_t>(parameters.getInt(shared.name));
			break;
		case Kind::Trigger:
			word = parameters.getTriggerCount(shared.name) & 0xFFu;
			break;
		case Kind::LayerWeight:
			for (const AnimationLayer& layer : animation->getAnimator().getLayers()) {
				if (layer.name != shared.name) continue;
				net::packFloat(layer.weight, word);
				break;
			}
			break;
	}
	return word;
}

bool NetworkAnimationComponent::capturePlayback(uint32_t* words) const {
	SkeletalAnimationComponent* animation = findAnimation();
	const NetworkIdentityComponent* identity = NetworkIdentityComponent::find(*owner());
	const std::optional<double> now =
			identity != nullptr ? identity->_shownSeconds() : std::nullopt;
	Playback current;
	double duration = 0.0;
	if (animation != nullptr && now) {
		SkeletalAnimator& animator = animation->getAnimator();
		if (const SkeletalClip* clip = animator.getCurrentClip()) {
			const std::vector<std::string>& names = clipNames(*animation);
			const auto name = std::lower_bound(names.begin(), names.end(), clip->getName());
			if (name != names.end() && *name == clip->getName()) {
				const PlaybackClock& clock = *animator.getClock();
				duration = clock.getDuration();
				current.clip = static_cast<uint32_t>(name - names.begin()) + 1;
				current.start = animator.getPlayCount() & 0xFFu;
				current.loop = clock.getLoopMode();
				current.speed = clock.isPaused() ? 0.0f : clock.getSpeed();
				current.phase = clock.getPhase();
				current.anchorSeconds = *now;
				current.fadeSeconds = animator.getFadeSeconds();
			}
		}
	}
	bool same = current.clip == m_sent.clip && current.start == m_sent.start &&
				current.loop == m_sent.loop && current.speed == m_sent.speed;
	if (same && current.clip != 0) {
		const double expected =
				foldPhase(m_sent.phase + (*now - m_sent.anchorSeconds) * m_sent.speed, duration,
						current.loop);
		same = std::fabs(phaseError(expected, current.phase, duration, current.loop)) <=
			   kSendTolerance * std::max(1.0, std::fabs(double(current.speed)));
	}
	if (!same) m_sent = current;

	uint64_t anchor = 0;
	std::memcpy(&anchor, &m_sent.anchorSeconds, sizeof(anchor));
	words[0] = m_sent.clip;
	words[1] = m_sent.start;
	words[2] = static_cast<uint32_t>(m_sent.loop);
	net::packFloat(m_sent.speed, words[3]);
	net::packFloat(m_sent.phase, words[4]);
	words[5] = static_cast<uint32_t>(anchor);
	words[6] = static_cast<uint32_t>(anchor >> 32);
	net::packFloat(m_sent.fadeSeconds, words[7]);
	return true;
}

// ---- Client -----------------------------------------------------------------

bool NetworkAnimationComponent::receiveShared(size_t index, uint32_t word) {
	const Kind kind = m_shared[index].kind;
	float value = 0.0f;
	if ((kind == Kind::Float || kind == Kind::LayerWeight) && !net::unpackFloat(word, value)) {
		return false;
	}
	if (m_received.size() != m_shared.size()) {
		// The spawn carries every field. What fired before then is past.
		m_received.resize(m_shared.size());
		m_unfired.assign(m_shared.size(), 0);
		for (size_t i = 0; i < m_shared.size(); i++) m_received[i] = i == index ? word : 0;
		m_spawnFields = m_shared.size();
	}
	if (m_spawnFields > 0) {
		m_spawnFields--;
	} else if (kind == Kind::Trigger) {
		const uint32_t fired = (word - m_received[index]) & 0xFFu;
		// A step back means that the host's count began again.
		if (fired < 128)
			m_unfired[index] = static_cast<uint8_t>(std::min(255u, m_unfired[index] + fired));
	}
	m_received[index] = word;
	return true;
}

bool NetworkAnimationComponent::receivePlayback(const uint32_t* words) {
	Playback playback;
	playback.clip = words[0];
	playback.start = words[1];
	const uint64_t anchor = (static_cast<uint64_t>(words[6]) << 32) | words[5];
	std::memcpy(&playback.anchorSeconds, &anchor, sizeof(anchor));
	if (words[2] > static_cast<uint32_t>(LoopMode::PingPong) ||
			!net::unpackFloat(words[3], playback.speed) ||
			!net::unpackFloat(words[4], playback.phase) ||
			!net::unpackFloat(words[7], playback.fadeSeconds) || playback.fadeSeconds < 0.0f ||
			!limits::within(playback.anchorSeconds, limits::kSeconds) ||
			!limits::within(playback.speed, limits::kAnimation) ||
			!limits::within(playback.phase, limits::kAnimation) ||
			!limits::within(playback.fadeSeconds, limits::kAnimation)) {
		return false;
	}
	playback.loop = static_cast<LoopMode>(words[2]);
	const SkeletalAnimationComponent* animation = findAnimation();
	if (animation != nullptr && playback.clip > clipNames(*animation).size()) return false;
	if (m_upcoming.size() == kMaxUpcoming) {
		m_shown = m_upcoming.front();
		m_upcoming.pop_front();
	}
	m_upcoming.push_back(playback);
	return true;
}

void NetworkAnimationComponent::process(float delta) {
	WorldObject* object = world_object();
	if (object == nullptr || (m_upcoming.empty() && !m_hasShown)) return;
	const NetworkIdentityComponent* identity = NetworkIdentityComponent::find(*object);
	if (identity == nullptr || identity->hasAuthority()) return;
	SkeletalAnimationComponent* animation = findAnimation();
	if (animation == nullptr) return;
	// The host moves the object, or prediction does.
	animation->setAutoApplyRootMotion(false);
	const std::optional<double> seconds = identity->_shownSeconds();
	if (!seconds) return;
	// The first state is shown at once, whatever its moment; there is no earlier one.
	while (!m_upcoming.empty() && (!m_hasShown || m_upcoming.front().anchorSeconds <= *seconds)) {
		m_shown = m_upcoming.front();
		m_hasShown = true;
		m_upcoming.pop_front();
	}
	if (m_ownerDrives && identity->isLocallyOwned()) {
		std::fill(m_unfired.begin(), m_unfired.end(), uint8_t{0});
		return;
	}
	m_shownFor = std::min(m_shownFor + delta, kSettlingSeconds);
	applyShared(animation->getAnimator());
	applyPlayback(*animation, *seconds);
}

void NetworkAnimationComponent::applyShared(SkeletalAnimator& animator) {
	AnimationParameters& parameters = animator.getParameters();
	for (size_t i = 0; i < m_received.size(); i++) {
		const std::string& name = m_shared[i].name;
		float value = 0.0f;
		switch (m_shared[i].kind) {
			case Kind::Float:
				net::unpackFloat(m_received[i], value);
				parameters.setFloat(name, value);
				break;
			case Kind::Bool:
				parameters.setBool(name, m_received[i] != 0);
				break;
			case Kind::Int:
				parameters.setInt(name, static_cast<int32_t>(m_received[i]));
				break;
			case Kind::Trigger:
				if (m_unfired[i] > 0 && !parameters.isTriggerSet(name)) {
					m_unfired[i]--;
					parameters.setTrigger(name);
				}
				break;
			case Kind::LayerWeight:
				net::unpackFloat(m_received[i], value);
				animator.setLayerWeight(name, value);
				break;
		}
	}
}

void NetworkAnimationComponent::applyPlayback(
		SkeletalAnimationComponent& animation, double seconds) {
	SkeletalAnimator& animator = animation.getAnimator();
	const std::vector<std::string>& names = clipNames(animation);
	if (m_shown.clip == 0 || m_shown.clip > names.size()) {
		// A pose graph assigned here is none of the host's business.
		if (animator.getCurrentClip() != nullptr) animation.stop();
		m_started = false;
		return;
	}
	const std::string& name = names[m_shown.clip - 1];
	const SkeletalClip* playing = animator.getCurrentClip();
	const bool begins = !m_started || playing == nullptr || playing->getName() != name ||
						m_playedStart != m_shown.start;
	if (begins) {
		// A late arrival has no earlier clip from which to fade.
		animation.crossFade(name, m_started ? m_shown.fadeSeconds : 0.0f, m_shown.loop);
		m_started = true;
		m_playedStart = m_shown.start;
	}
	PlaybackClock& clock = *animator.getClock();
	clock.setLoopMode(m_shown.loop);
	const double speed = m_shown.speed;
	const double duration = clock.getDuration();
	const double elapsed = std::max(0.0, seconds - m_shown.anchorSeconds);
	const double phase = foldPhase(m_shown.phase + elapsed * speed, duration, m_shown.loop);
	const double error = phaseError(clock.getPhase(), phase, duration, m_shown.loop);
	const double jump = (m_shownFor < kSettlingSeconds ? kSettlingJumpSeconds : kJumpSeconds) *
						std::max(1.0, std::fabs(speed));
	if (begins || speed == 0.0 || std::fabs(error) > jump) {
		if (error != 0.0) clock.seekPhase(static_cast<float>(phase));
		clock.setSpeed(m_shown.speed);
	} else {
		const double limit = kMaxRateChange * std::fabs(speed);
		clock.setSpeed(static_cast<float>(speed + std::clamp(error * 2.0, -limit, limit)));
	}
}

}  // namespace bird
