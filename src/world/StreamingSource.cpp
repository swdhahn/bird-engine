#include "StreamingSource.h"

#include <algorithm>

namespace bird {

namespace {

std::vector<StreamingSource*>& registry() {
	static std::vector<StreamingSource*> sources;
	return sources;
}

}  // namespace

StreamingSource::~StreamingSource() {
	StreamingSource::deinit();
}

void StreamingSource::init() {
	registry().push_back(this);
}

void StreamingSource::deinit() {
	auto& sources = registry();
	sources.erase(std::remove(sources.begin(), sources.end(), this), sources.end());
}

const std::vector<StreamingSource*>& StreamingSource::all() {
	return registry();
}

}  // namespace bird
