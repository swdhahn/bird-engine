#include "ThreadedUdpSocket.h"

#include <chrono>
#include <cstring>
#include <stdexcept>

namespace bird {
namespace {

/** Bounds how long destruction waits for the thread. */
constexpr int kWaitMilliseconds = 20;

}  // namespace

ThreadedUdpSocket::ThreadedUdpSocket(const std::string& bindAddress, uint16_t port)
	: m_socket(bindAddress, port), m_thread([this] { receiveLoop(); }) {}

ThreadedUdpSocket::~ThreadedUdpSocket() {
	m_stopping.store(true, std::memory_order_relaxed);
	m_thread.join();
}

void ThreadedUdpSocket::receiveLoop() {
	Datagram discarded;
	while (!m_stopping.load(std::memory_order_relaxed)) {
		if (!m_socket.waitReadable(kWaitMilliseconds)) continue;
		// A full ring still drains the socket, or this loop would spin on data
		// that nobody takes.
		Datagram* slot = m_arrived.back();
		Datagram& target = slot != nullptr ? *slot : discarded;
		if (!m_socket.receive(target.from, target.bytes.data(), target.bytes.size(), target.size)) {
			// Readable, yet nothing usable: a persistent error must not spin.
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		} else if (slot != nullptr) {
			m_arrived.push();
		}
	}
}

bool ThreadedUdpSocket::receive(NetEndpoint& from, uint8_t* buffer, size_t capacity, size_t& size) {
	if (buffer == nullptr || capacity < kNetMaxDatagram) {
		throw std::invalid_argument("ThreadedUdpSocket: the buffer must hold any datagram");
	}
	const Datagram* datagram = m_arrived.front();
	if (datagram == nullptr) return false;
	from = datagram->from;
	size = datagram->size;
	std::memcpy(buffer, datagram->bytes.data(), size);
	m_arrived.pop();
	return true;
}

}  // namespace bird
