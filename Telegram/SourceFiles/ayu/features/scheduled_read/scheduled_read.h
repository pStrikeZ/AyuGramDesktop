#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <vector>

namespace Main {
class Session;
} // namespace Main

namespace ScheduledRead {

enum class TriggerType {
	Interval,
	Weekly,
	OnStartup,
};

enum class ScopeType {
	All,
	Folders,
};

struct Rule {
	QString id;
	bool enabled = true;
	TriggerType trigger = TriggerType::Weekly;
	int intervalMinutes = 60;
	uint8 daysMask = 0x7F; // bit 0 = Mon .. bit 6 = Sun
	QStringList times = { u"23:00"_q };
	ScopeType scope = ScopeType::All;
	QVector<int32> folderIds;
	bool includeArchived = false;
};

void Init();

[[nodiscard]] std::vector<Rule> GetRules(uint64 userId);
void SetRules(uint64 userId, std::vector<Rule> rules);
[[nodiscard]] rpl::producer<> ConfigUpdates();

[[nodiscard]] bool RunRule(
	not_null<Main::Session*> session,
	const Rule &rule,
	bool manual = false);

[[nodiscard]] QStringList ParseTimesText(const QString &text);
[[nodiscard]] QString FormatTimesText(const QStringList &times);
[[nodiscard]] QString GenerateRuleId();

} // namespace ScheduledRead
