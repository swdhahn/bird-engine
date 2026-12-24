#include "NetSimulator.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace bird {
namespace {

bool isProbability(double value) {
	return value >= 0.0 && value <= 1.0;
}
bool isDelay(double value) {
	return std::isfinite(value) && value >= 0.0;
}

}  // namespace

NetSimulator::NetSimulator(NetSocket& inner, const NetConditions& conditions, uint32_t seed)
	: m_inner(inner), m_random(seed) {
	setConditions(conditions);
}

void NetSimulator::requireValid(const NetConditions& conditions) {
	if (!isDelay(conditions.latencySeconds) || !isDelay(conditions.jitterSeconds) ||
			!isProbability(conditions.lossProbability) ||
			!isProbability(conditions.duplicateProbability)) {
		throw std::invalid_argument("NetSimulator: invalid conditions");
	}
}

void NetSimulator::setConditions(const NetConditions& conditions) {
	requireValid(conditions);
	m_conditions = conditions;
}

// Standard distributions differ between library vendors; this scaling does not.
double NetSimulator::roll() {
	return static_cast<double>(m_random()) / 4294967296.0;
}

bool NetSimulator::laterThan(const Pending& left, const Pending& right) {
	if (left.dueSeconds != right.dueSeconds) return left.dueSeconds > right.dueSeconds;
	return left.order > right.order;
}

void NetSimulator::schedule(const NetEndpoint& to, const uint8_t* data, size_t size) {
	Pending pending;
	pending.dueSeconds = m_now + m_conditions.latencySeconds + roll() * m_conditions.jitterSeconds;
	pending.order = m_nextOrder++;
	pending.to = to;
	pending.bytes.assign(data, data + size);
	m_pending.push_back(std::move(pending));
	std::push_heap(m_pending.begin(), m_pending.end(), laterThan);
}

bool NetSimulator::send(const NetEndpoint& to, const uint8_t* data, size_t size) {
	requireSendable(data, size);
	if (m_conditions.perfect() && m_pending.empty()) return m_inner.send(to, data, size);
	const bool lost = roll() < m_conditions.lossProbability;
	const bool duplicated = roll() < m_conditions.duplicateProbability;
	if (lost) return true;
	schedule(to, data, size);
	if (duplicated) schedule(to, data, size);
	return true;
}

void NetSimulator::update(double nowSeconds) {
	if (!std::isfinite(nowSeconds)) {
		throw std::invalid_argument("NetSimulator: clock is non-finite");
	}
	m_now = std::max(m_now, nowSeconds);
	m_inner.update(nowSeconds);
	while (!m_pending.empty() && m_pending.front().dueSeconds <= m_now) {
		std::pop_heap(m_pending.begin(), m_pending.end(), laterThan);
		const Pending due = std::move(m_pending.back());
		m_pending.pop_back();
		m_inner.send(due.to, due.bytes.data(), due.bytes.size());
	}
}

}  // namespace bird
