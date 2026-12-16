#include "ayu/features/scheduled_read/scheduled_read.h"

#include "ayu/ayu_settings.h"
#include "ayu/utils/telegram_helpers.h"
#include "base/timer.h"
#include "core/application.h"
#include "data/data_chat_filters.h"
#include "data/data_folder.h"
#include "data/data_session.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "ui/toast/toast.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <map>
#include <mutex>

namespace ScheduledRead {
namespace {

constexpr auto kTickIntervalMs = crl::time(15 * 1000);
constexpr auto kStartupDelayMs = qint64(6000);

struct State {
	std::mutex mutex;
	std::map<uint64, std::vector<Rule>> byUser;
	bool loaded = false;
	std::map<uint64, qint64> sessionSeenMs;
	QSet<QString> startupFired;
	std::map<QString, qint64> intervalLastFiredMs;
	std::map<QString, QString> weeklyLastMinute;
	std::unique_ptr<base::Timer> timer;
	rpl::event_stream<> updates;
};

State &GetState() {
	static State instance;
	return instance;
}

QString ConfigPath() {
	return cWorkingDir() + u"tdata/scheduled_read.json"_q;
}

QString TriggerToString(TriggerType t) {
	switch (t) {
	case TriggerType::Interval: return u"interval"_q;
	case TriggerType::Weekly: return u"weekly"_q;
	case TriggerType::OnStartup: return u"startup"_q;
	}
	return u"weekly"_q;
}

TriggerType TriggerFromString(const QString &s) {
	if (s == u"interval"_q) {
		return TriggerType::Interval;
	} else if (s == u"startup"_q) {
		return TriggerType::OnStartup;
	}
	return TriggerType::Weekly;
}

QString ScopeToString(ScopeType s) {
	return (s == ScopeType::Folders) ? u"folders"_q : u"all"_q;
}

ScopeType ScopeFromString(const QString &s) {
	return (s == u"folders"_q) ? ScopeType::Folders : ScopeType::All;
}

void LoadLocked(State &st) {
	if (st.loaded) {
		return;
	}
	st.loaded = true;
	QFile f(ConfigPath());
	if (!f.open(QIODevice::ReadOnly)) {
		return;
	}
	QJsonParseError err;
	const auto doc = QJsonDocument::fromJson(f.readAll(), &err);
	if (err.error != QJsonParseError::NoError || !doc.isObject()) {
		return;
	}
	const auto accountsObj = doc.object().value(u"accounts"_q).toObject();
	for (auto it = accountsObj.begin(); it != accountsObj.end(); ++it) {
		bool ok = false;
		const auto uid = it.key().toULongLong(&ok);
		if (!ok || !uid) {
			continue;
		}
		std::vector<Rule> rules;
		for (const auto &v : it.value().toArray()) {
			const auto obj = v.toObject();
			Rule r;
			r.id = obj.value(u"id"_q).toString();
			if (r.id.isEmpty()) {
				r.id = GenerateRuleId();
			}
			r.enabled = obj.value(u"enabled"_q).toBool(true);
			r.trigger = TriggerFromString(obj.value(u"trigger"_q).toString());
			r.intervalMinutes = std::max(1, obj.value(u"interval_minutes"_q).toInt(60));
			r.daysMask = static_cast<uint8>(obj.value(u"days_mask"_q).toInt(0x7F) & 0x7F);
			r.times.clear();
			for (const auto &tv : obj.value(u"times"_q).toArray()) {
				const auto ts = tv.toString().trimmed();
				if (!ts.isEmpty()) {
					r.times.push_back(ts);
				}
			}
			r.scope = ScopeFromString(obj.value(u"scope"_q).toString());
			for (const auto &fv : obj.value(u"folder_ids"_q).toArray()) {
				const auto fid = fv.toInt();
				if (fid > 0) {
					r.folderIds.push_back(fid);
				}
			}
			r.includeArchived = obj.value(u"include_archived"_q).toBool(false);
			rules.push_back(std::move(r));
		}
		if (!rules.empty()) {
			st.byUser[uid] = std::move(rules);
		}
	}
}

void SaveLocked(State &st) {
	const auto path = ConfigPath();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QJsonObject accountsObj;
	for (const auto &[uid, rules] : st.byUser) {
		if (rules.empty()) {
			continue;
		}
		QJsonArray arr;
		for (const auto &r : rules) {
			QJsonObject obj;
			obj.insert(u"id"_q, r.id);
			obj.insert(u"enabled"_q, r.enabled);
			obj.insert(u"trigger"_q, TriggerToString(r.trigger));
			obj.insert(u"interval_minutes"_q, r.intervalMinutes);
			obj.insert(u"days_mask"_q, int(r.daysMask));
			QJsonArray times;
			for (const auto &t : r.times) {
				times.push_back(t);
			}
			obj.insert(u"times"_q, times);
			obj.insert(u"scope"_q, ScopeToString(r.scope));
			QJsonArray fids;
			for (const auto fid : r.folderIds) {
				fids.push_back(int(fid));
			}
			obj.insert(u"folder_ids"_q, fids);
			obj.insert(u"include_archived"_q, r.includeArchived);
			arr.push_back(obj);
		}
		accountsObj.insert(QString::number(uid), arr);
	}
	QJsonObject root;
	root.insert(u"accounts"_q, accountsObj);
	QSaveFile sf(path);
	if (sf.open(QIODevice::WriteOnly)) {
		sf.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		sf.commit();
	}
}

bool IsGhostSuppressed(uint64 userId) {
	const auto &ghost = AyuSettings::ghost(userId);
	return ghost.isGhostModeActive() || !ghost.sendReadMessages();
}

void Tick() {
	const auto nowDt = QDateTime::currentDateTime();
	const auto nowMs = nowDt.toMSecsSinceEpoch();
	const auto dayBit = static_cast<uint8>(1u << (nowDt.date().dayOfWeek() - 1));
	const auto hhmm = nowDt.toString(u"HH:mm"_q);
	const auto minuteKey = nowDt.toString(u"yyyy-MM-dd HH:mm"_q);

	std::vector<std::pair<not_null<Main::Session*>, Rule>> toRun;
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		LoadLocked(st);
		for (const auto &[index, account] : Core::App().domain().accounts()) {
			const auto session = account->maybeSession();
			if (!session) {
				continue;
			}
			const auto uid = session->userId().bare;
			if (!st.sessionSeenMs.contains(uid)) {
				st.sessionSeenMs[uid] = nowMs;
			}
			const auto it = st.byUser.find(uid);
			if (it == st.byUser.end()) {
				continue;
			}
			for (const auto &rule : it->second) {
				if (!rule.enabled) {
					continue;
				}
				const auto rk = u"%1:%2"_q.arg(uid).arg(rule.id);
				if (rule.trigger == TriggerType::OnStartup) {
					if (!st.startupFired.contains(rk)
						&& (nowMs - st.sessionSeenMs[uid]) >= kStartupDelayMs) {
						st.startupFired.insert(rk);
						toRun.emplace_back(session, rule);
					}
				} else if (rule.trigger == TriggerType::Interval) {
					if (!st.intervalLastFiredMs.contains(rk)) {
						st.intervalLastFiredMs[rk] = nowMs;
					} else {
						const auto periodMs = qint64(std::max(1, rule.intervalMinutes)) * 60'000;
						if ((nowMs - st.intervalLastFiredMs[rk]) >= periodMs) {
							st.intervalLastFiredMs[rk] = nowMs;
							toRun.emplace_back(session, rule);
						}
					}
				} else if (rule.trigger == TriggerType::Weekly) {
					if ((rule.daysMask & dayBit)
						&& rule.times.contains(hhmm)
						&& st.weeklyLastMinute[rk] != minuteKey) {
						st.weeklyLastMinute[rk] = minuteKey;
						toRun.emplace_back(session, rule);
					}
				}
			}
		}
	}

	for (const auto &[session, rule] : toRun) {
		RunRule(session, rule, false);
	}
}

} // namespace

void Init() {
	auto &st = GetState();
	{
		std::lock_guard<std::mutex> lock(st.mutex);
		LoadLocked(st);
		if (st.timer) {
			return;
		}
		st.timer = std::make_unique<base::Timer>([] {
			Tick();
		});
	}
	st.timer->callEach(kTickIntervalMs);
}

std::vector<Rule> GetRules(uint64 userId) {
	auto &st = GetState();
	std::lock_guard<std::mutex> lock(st.mutex);
	LoadLocked(st);
	const auto it = st.byUser.find(userId);
	return (it != st.byUser.end()) ? it->second : std::vector<Rule>();
}

void SetRules(uint64 userId, std::vector<Rule> rules) {
	auto &st = GetState();
	{
		std::lock_guard<std::mutex> lock(st.mutex);
		LoadLocked(st);
		if (rules.empty()) {
			st.byUser.erase(userId);
		} else {
			st.byUser[userId] = std::move(rules);
		}
		SaveLocked(st);
	}
	st.updates.fire({});
}

rpl::producer<> ConfigUpdates() {
	return GetState().updates.events();
}

bool RunRule(
		not_null<Main::Session*> session,
		const Rule &rule,
		bool manual) {
	const auto uid = session->userId().bare;
	if (IsGhostSuppressed(uid)) {
		if (manual) {
			Ui::Toast::Show(u"Skipped: Ghost Mode is active for this account"_q);
		}
		return false;
	}
	if (rule.scope == ScopeType::All) {
		MarkAsReadChatList(session->data().chatsList());
	} else {
		auto &filters = session->data().chatsFilters();
		for (const auto fid : rule.folderIds) {
			if (fid > 0) {
				MarkAsReadChatList(filters.chatsList(FilterId(fid)));
			}
		}
	}
	if (rule.includeArchived) {
		if (const auto archive = session->data().folderLoaded(Data::Folder::kId)) {
			MarkAsReadChatList(session->data().chatsList(archive));
		}
	}
	return true;
}

QStringList ParseTimesText(const QString &text) {
	QStringList out;
	QSet<QString> seen;
	static const QRegularExpression sep(u"[,，\\s;]+"_q);
	for (const auto &part : text.split(sep, Qt::SkipEmptyParts)) {
		const auto pieces = part.split(':');
		if (pieces.size() != 2) {
			continue;
		}
		bool okH = false;
		bool okM = false;
		const auto h = pieces[0].toInt(&okH);
		const auto m = pieces[1].toInt(&okM);
		if (!okH || !okM || h < 0 || h > 23 || m < 0 || m > 59) {
			continue;
		}
		const auto formatted = u"%1:%2"_q
			.arg(h, 2, 10, QChar('0'))
			.arg(m, 2, 10, QChar('0'));
		if (!seen.contains(formatted)) {
			seen.insert(formatted);
			out.push_back(formatted);
		}
	}
	out.sort();
	return out;
}

QString FormatTimesText(const QStringList &times) {
	return times.join(u", "_q);
}

QString GenerateRuleId() {
	return QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
}

} // namespace ScheduledRead
