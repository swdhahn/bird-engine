#ifndef BIRD_NETWORK_DISCOVERY_SERVERQUERY_H
#define BIRD_NETWORK_DISCOVERY_SERVERQUERY_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../crypto/NetCrypto.h"

namespace bird {

/**
 * What a public server tells anybody who asks, before a connection exists.
 *
 * One datagram asks, one answers. The question is padded beyond the largest
 * answer, so a forged sender address cannot turn a server against a third
 * party. The server signs its answer together with the random id of the
 * question, so an answer can be neither forged nor kept for later.
 */
namespace query {

/** Size of every question. No answer is larger. */
constexpr size_t kQuestionBytes = 512;
/** Longest name, level, or game id that an answer carries. */
constexpr size_t kMaxTextBytes = 64;

using QuestionId = std::array<uint8_t, 16>;

struct Question {
	/** Random, so that nobody can answer in advance. */
	QuestionId id{};
	/** Only servers of this game answer. */
	std::string gameId;
};

/** Description of a server. */
struct ServerInfo {
	std::string name;
	std::string level;
	std::string gameId;
	uint16_t players = 0;
	uint16_t maxPlayers = 0;
	bool passwordRequired = false;
};

struct Answer {
	QuestionId id{};
	ServerInfo info;
	ServerPublicKey key{};
};

/** True when a datagram claims to be a question, or an answer respectively. */
bool isQuestion(const uint8_t* data, size_t size);
bool isAnswer(const uint8_t* data, size_t size);

/** @throws std::invalid_argument when the game id is too long. */
std::vector<uint8_t> writeQuestion(const Question& question);
std::optional<Question> readQuestion(const uint8_t* data, size_t size);

/** @throws std::invalid_argument when a text is too long. */
std::vector<uint8_t> writeAnswer(
		const QuestionId& id, const ServerInfo& info, const ServerIdentity& identity);

/** Reads the id alone, to discard unexpected answers without cryptography. */
std::optional<QuestionId> readAnswerId(const uint8_t* data, size_t size);
/** @return Nothing for a malformed answer or a false signature. */
std::optional<Answer> readAnswer(const uint8_t* data, size_t size);

}  // namespace query
}  // namespace bird

#endif	// BIRD_NETWORK_DISCOVERY_SERVERQUERY_H
