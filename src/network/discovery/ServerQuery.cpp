#include "ServerQuery.h"

#include <stdexcept>

#include "../../util/Utf8.h"
#include "../wire/NetBuffer.h"

namespace bird::query {
namespace {

/** Kinds 1 to 6 belong to the handshake and to established connections. */
constexpr uint8_t kQuestion = 7;
constexpr uint8_t kAnswer = 8;
/** Changes with the layout below. Other versions remain unanswered. */
constexpr uint8_t kVersion = 1;
constexpr size_t kSignatureBytes = std::tuple_size_v<ServerSignature>;

/** Kind, version, id, three texts, players, capacity, password, key, signature. */
constexpr size_t kLargestAnswer =
		2 + 16 + 3 * (2 + kMaxTextBytes) + 2 + 2 + 1 + 32 + kSignatureBytes;
static_assert(kLargestAnswer < kQuestionBytes, "an answer must never amplify a question");

/** Prefixes the signed bytes, so that a signature is meaningless in any other protocol. */
constexpr char kContext[33] = "bird-engine server answer v1....";

std::vector<uint8_t> signedMessage(const uint8_t* body, size_t size) {
	std::vector<uint8_t> message(kContext, kContext + 32);
	message.insert(message.end(), body, body + size);
	return message;
}

bool isKind(uint8_t kind, const uint8_t* data, size_t size) {
	return data != nullptr && size > 0 && data[0] == kind;
}

bool readText(ByteReader& reader, std::string& out) {
	return reader.str16(out) && (out.empty() || utf8::isPrintable(out, kMaxTextBytes));
}

void writeText(ByteWriter& writer, const std::string& text) {
	if (text.size() > kMaxTextBytes) throw std::invalid_argument("ServerQuery: text is too long");
	writer.str16(text);
}

/** Reads kind and version. */
bool readStart(ByteReader& reader, uint8_t expected) {
	uint8_t kind = 0;
	uint8_t version = 0;
	return reader.u8(kind) && kind == expected && reader.u8(version) && version == kVersion;
}

}  // namespace

bool isQuestion(const uint8_t* data, size_t size) {
	return isKind(kQuestion, data, size);
}

bool isAnswer(const uint8_t* data, size_t size) {
	return isKind(kAnswer, data, size);
}

std::vector<uint8_t> writeQuestion(const Question& question) {
	ByteWriter writer;
	writer.reserve(kQuestionBytes);
	writer.u8(kQuestion);
	writer.u8(kVersion);
	writer.bytes(question.id.data(), question.id.size());
	writeText(writer, question.gameId);
	std::vector<uint8_t> datagram = writer.data();
	datagram.resize(kQuestionBytes);
	return datagram;
}

std::optional<Question> readQuestion(const uint8_t* data, size_t size) {
	if (size != kQuestionBytes) return std::nullopt;
	ByteReader reader(data, size);
	Question question;
	if (!readStart(reader, kQuestion) || !reader.bytes(question.id.data(), question.id.size()) ||
			!readText(reader, question.gameId)) {
		return std::nullopt;
	}
	return question;
}

std::vector<uint8_t> writeAnswer(
		const QuestionId& id, const ServerInfo& info, const ServerIdentity& identity) {
	ByteWriter writer;
	writer.reserve(kLargestAnswer);
	writer.u8(kAnswer);
	writer.u8(kVersion);
	writer.bytes(id.data(), id.size());
	writeText(writer, info.name);
	writeText(writer, info.level);
	writeText(writer, info.gameId);
	writer.u16(info.players);
	writer.u16(info.maxPlayers);
	writer.u8(info.passwordRequired ? 1 : 0);
	writer.bytes(identity.publicKey().data(), identity.publicKey().size());
	const auto message = signedMessage(writer.data().data(), writer.data().size());
	const ServerSignature signature = identity.sign(message.data(), message.size());
	writer.bytes(signature.data(), signature.size());
	return writer.data();
}

std::optional<QuestionId> readAnswerId(const uint8_t* data, size_t size) {
	ByteReader reader(data, size);
	QuestionId id{};
	if (size > kLargestAnswer || !readStart(reader, kAnswer) ||
			!reader.bytes(id.data(), id.size())) {
		return std::nullopt;
	}
	return id;
}

std::optional<Answer> readAnswer(const uint8_t* data, size_t size) {
	ByteReader reader(data, size);
	Answer answer;
	uint8_t password = 0;
	ServerSignature signature{};
	if (size > kLargestAnswer || !readStart(reader, kAnswer) ||
			!reader.bytes(answer.id.data(), answer.id.size()) ||
			!readText(reader, answer.info.name) || !readText(reader, answer.info.level) ||
			!readText(reader, answer.info.gameId) || !reader.u16(answer.info.players) ||
			!reader.u16(answer.info.maxPlayers) || !reader.u8(password) || password > 1 ||
			!reader.bytes(answer.key.data(), answer.key.size()) ||
			!reader.bytes(signature.data(), signature.size()) || !reader.exhausted()) {
		return std::nullopt;
	}
	answer.info.passwordRequired = password == 1;
	const auto message = signedMessage(data, size - kSignatureBytes);
	if (!verifySignature(answer.key, message.data(), message.size(), signature)) {
		return std::nullopt;
	}
	return answer;
}

}  // namespace bird::query
