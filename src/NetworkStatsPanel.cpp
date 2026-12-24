#include "NetworkStatsPanel.h"

#include <string>

#include "scene/2D/UILabel.h"
#include "scene/2D/UIPanel.h"
#include "scene/2D/UIStack.h"

namespace bird {
namespace {

constexpr double kRefreshSeconds = 0.5;

}  // namespace

NetworkStatsPanel::NetworkStatsPanel(UIObject& root)
	: m_root(root),
	  m_panel(root.add<UIPanel>()),
	  m_column(m_panel->add<UIStack>(UIAxis::Vertical)) {
	m_panel->setAnchor(UIAlignment::TopRight);
	m_panel->setPivot(UIAlignment::TopRight);
	m_panel->setOffset(Vector2(-12.0f, 12.0f));
	m_panel->setWidth(UISizeRule::fit());
	m_panel->setHeight(UISizeRule::fit());
	m_panel->setPadding(UIInsets{10.0f, 8.0f, 10.0f, 8.0f});
	m_column->setWidth(UISizeRule::fit());
	m_column->setHeight(UISizeRule::fit());
	m_column->setGap(3.0f);
}

NetworkStatsPanel::~NetworkStatsPanel() {
	m_root.removeChild(m_panel);
}

void NetworkStatsPanel::update(
		const NetSession& session, const ReplicationSystem& replication, double nowSeconds) {
	if (nowSeconds < m_nextRefresh) return;
	m_nextRefresh = nowSeconds + kRefreshSeconds;
	const std::vector<std::string> lines = m_report.describe(session, replication, nowSeconds);
	while (m_labels.size() < lines.size()) m_labels.push_back(m_column->add<UILabel>());
	for (size_t index = 0; index < m_labels.size(); index++) {
		const bool used = index < lines.size();
		m_labels[index]->setVisible(used);
		if (used) m_labels[index]->setText(lines[index]);
	}
}

}  // namespace bird
