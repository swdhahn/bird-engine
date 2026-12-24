#ifndef BIRD_NETWORKSTATSPANEL_H
#define BIRD_NETWORKSTATSPANEL_H

#include <vector>

#include "network/NetStatsReport.h"

namespace bird {

class UILabel;
class UIObject;
class UIPanel;
class UIStack;

/** Displays a NetStatsReport in the upper right corner, refreshed twice per second. */
class NetworkStatsPanel {
   public:
	/** @param root UI root, which owns the widgets and must outlive this object. */
	explicit NetworkStatsPanel(UIObject& root);
	~NetworkStatsPanel();

	NetworkStatsPanel(const NetworkStatsPanel&) = delete;
	NetworkStatsPanel& operator=(const NetworkStatsPanel&) = delete;

	/** Call once per frame. */
	void update(const NetSession& session, const ReplicationSystem& replication, double nowSeconds);

   private:
	UIObject& m_root;
	UIPanel* m_panel;
	UIStack* m_column;
	std::vector<UILabel*> m_labels;
	NetStatsReport m_report;
	double m_nextRefresh = 0.0;
};

}  // namespace bird

#endif	// BIRD_NETWORKSTATSPANEL_H
