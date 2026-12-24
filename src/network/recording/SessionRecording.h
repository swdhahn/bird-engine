#ifndef BIRD_NETWORK_RECORDING_SESSIONRECORDING_H
#define BIRD_NETWORK_RECORDING_SESSIONRECORDING_H

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../connection/NetConnection.h"
#include "../crypto/SealedFile.h"
#include "../session/ServerSettings.h"

namespace bird {

/** Size at which a recording ends. */
constexpr uint64_t kMaxRecordingBytes = 256ull * 1024 * 1024;

/** What a replay must know before the first frame. */
struct RecordingHeader {
	/** True for the recording of a host. */
	bool hosting = false;
	/** The host's own player; empty on a dedicated server. */
	std::string playerName;
	/** The host's own identity; see NetSession::playerId(). */
	std::string playerId;
	/** Without password hash, key file, and address, which are never recorded. */
	ServerSettings settings;
};

/** Something that reached the session from outside. */
struct RecordedEvent {
	enum class Kind : uint8_t {
		/** A message from a peer: `envelope`, `channel`, `bytes`. */
		Message = 1,
		/** Host: a player named `text` was admitted, identified as `playerId`. */
		Joined = 2,
		/** Host: a player left, because of `text`. */
		Left = 3,
		/** Host: `seconds` is the round trip measured from now on. */
		Delay = 4,
		/** Client: the session ended, because of `text`. */
		Ended = 5,
		/** Host: the link to a player failed, because of `text`; the place is held. */
		Lost = 7,
		/** Host: a lost player is back. */
		Returned = 8,
	};
	Kind kind = Kind::Message;
	uint32_t peerId = 0;
	NetChannel channel = NetChannel::Unreliable;
	uint8_t envelope = 0;
	std::vector<uint8_t> bytes;
	std::string text;
	std::string playerId;
	double seconds = 0.0;
};

/** One step of the local player's input. */
struct RecordedInput {
	uint32_t netId = 0;
	uint16_t bitCount = 0;
	std::vector<uint8_t> bytes;
};

/**
 * Writes what a session receives into an encrypted file, for diagnosis.
 *
 * The file holds decrypted game traffic, names and ids of players included, but
 * never a login, a proof of identity, a password, or a key: the session offers only game messages. Each
 * entry is stored before the engine acts upon it, so the file contains the
 * message that caused a crash. A full file or disk ends the recording, never
 * the session.
 */
class SessionRecorder {
   public:
	/** @throws NetCryptoError when the file exists already or cannot be created. */
	SessionRecorder(const std::string& path, const RecordingHeader& header,
			uint64_t maxBytes = kMaxRecordingBytes);

	void frame(double seconds);
	void message(uint32_t peerId, NetChannel channel, uint8_t envelope, const uint8_t* data,
			size_t size);
	void joined(uint32_t peerId, const std::string& name, const std::string& playerId);
	void lost(uint32_t peerId, const std::string& reason);
	void returned(uint32_t peerId);
	/** @param afterReceiving The player left while the frame was simulated. */
	void left(uint32_t peerId, const std::string& reason, bool afterReceiving);
	/** Stores the round trip when it differs from the one known. */
	void delay(uint32_t peerId, double seconds);
	void ended(const std::string& reason);
	void input(uint32_t netId, const uint8_t* bytes, uint16_t bitCount);

   private:
	void store(const std::vector<uint8_t>& entry);

	std::unique_ptr<SealedFileWriter> m_file;  // null once ended
	std::map<uint32_t, double> m_delays;
};

/** Reads a recording back, frame by frame. */
class SessionReplay {
   public:
	/**
	 * @throws NetError when the file or its key is missing, was altered, or
	 *         comes from an incompatible version.
	 */
	explicit SessionReplay(const std::string& path);

	const RecordingHeader& header() const {
		return m_header;
	}

	/**
	 * Advances to the next frame.
	 * @return False after the last one.
	 * @throws NetError when the file was altered.
	 */
	bool nextFrame();
	/** Time of the current frame on the recorded machine. */
	double seconds() const {
		return m_seconds;
	}
	/** Everything received in the current frame, in order. */
	const std::vector<RecordedEvent>& events() const {
		return m_events;
	}
	/** The next recorded input of this object in the current frame, or empty. */
	std::optional<RecordedInput> takeInput(uint32_t netId);

   private:
	std::string m_path;
	SealedFileReader m_file;
	RecordingHeader m_header;
	double m_seconds = 0.0;
	std::optional<double> m_upcoming;
	std::vector<RecordedEvent> m_events;
	/** Departures during the simulation, which the next frame must know. */
	std::vector<RecordedEvent> m_late;
	std::deque<RecordedInput> m_inputs;
};

}  // namespace bird

#endif	// BIRD_NETWORK_RECORDING_SESSIONRECORDING_H
