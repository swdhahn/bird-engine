#include "FrameStats.h"

namespace bird::frame_stats {

namespace {
FrameStats g_frame;
DrawCategory g_category = DrawCategory::Scene;
}  // namespace

void beginFrame() {
	g_frame = FrameStats{};
	g_category = DrawCategory::Scene;
}

void setCategory(DrawCategory category) {
	g_category = category;
}

void recordDraw(uint64_t triangles) {
	++g_frame.drawCalls;
	g_frame.triangles += triangles;
	if (g_category == DrawCategory::Shadow) ++g_frame.shadowDrawCalls;
	if (g_category == DrawCategory::Interface) ++g_frame.interfaceDrawCalls;
}

void recordUpload(uint64_t bytes) {
	g_frame.uploadBytes += bytes;
}

FrameStats& current() {
	return g_frame;
}

}  // namespace bird::frame_stats
