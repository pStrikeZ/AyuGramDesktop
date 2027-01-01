#include "ayu/features/comment_relay/comment_relay.h"

#include "apiwrap.h"
#include "api/api_sending.h"
#include "api/api_text_entities.h"
#include "api/api_unread_things.h"
#include "api/api_updates.h"
#include "ayu/utils/telegram_helpers.h"
#include "base/call_delayed.h"
#include "core/application.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_folder.h"
#include "data/data_forum.h"
#include "data/data_forum_topic.h"
#include "data/data_histories.h"
#include "data/data_message_reactions.h"
#include "data/data_peer.h"
#include "data/data_peer_values.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_user.h"
#include "data/data_web_page.h"
#include "data/stickers/data_stickers.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "history/history.h"
#include "history/history_item_components.h"
#include "history/history_unread_things.h"
#include "history/view/history_view_element.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "main/session/send_as_peers.h"
#include "mtproto/mtp_instance.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "styles/style_boxes.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/image/image.h"
#include "ui/text/text_utilities.h"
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
#include <QTemporaryFile>
#include <QTextStream>

#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>

namespace CommentRelay {
namespace {

constexpr auto kMaxFloodWaitSec = 3600;
constexpr auto kNegCacheSec = 300;
constexpr auto kMaxLogBytes = 2 * 1024 * 1024;
constexpr auto kReloadIntervalMs = 10000;

struct OriginInfo {
	ChannelId origChannel = 0;
	MsgId origMsgId = 0;
	QString discUsername;
	QString origUsername;
};

struct InflightEntry {
	std::vector<std::function<void(bool, const QString &)>> callbacks;
};

struct State {
	std::mutex mutex;
	Config cfg;
	bool loaded = false;
	qint64 lastCheckMs = 0;
	qint64 lastMtimeMs = 0;
	qint64 floodUntilSec = 0;
	std::map<std::pair<uint64, uint64>, std::pair<qint64, QString>> negCache;
	QSet<uint64> knownDisc;
	std::map<uint64, OriginInfo> origins;
	std::map<std::pair<uint64, uint64>, InflightEntry> inflight;
	std::map<std::pair<uint64, int64>, uint64> relayedMsgs;
	std::map<std::pair<uint64, int64>, std::vector<Data::ReactionId>> altReactions;
	std::map<std::pair<uint64, int64>, qint64> pendingReactionUntilMs;
	std::map<uint64, std::vector<MsgId>> aggregatedReplyLocalIds;
	std::map<uint64, std::set<std::pair<uint64, int64>>> aggregatedReplyKeys;
	std::map<std::pair<uint64, uint64>, qint64> lastRepliesFetchMs;
	rpl::event_stream<> updates;
};

State &GetState() {
	static State instance;
	return instance;
}

QString ConfigPath() {
	return cWorkingDir() + u"tdata/comment_relay.json"_q;
}

QString LogPath() {
	return cWorkingDir() + u"tdata/comment_relay.log"_q;
}

void AppendLog(const QString &line) {
	const auto path = LogPath();
	QFileInfo fi(path);
	if (fi.exists() && fi.size() > kMaxLogBytes) {
		QFile::remove(path + u".1"_q);
		QFile::rename(path, path + u".1"_q);
	}
	QDir().mkpath(fi.absolutePath());
	QFile f(path);
	if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
		QTextStream out(&f);
		out << u"[%1] %2\n"_q.arg(
			QDateTime::currentDateTime().toString(u"HH:mm:ss"_q),
			line);
	}
}

void LoadConfigLocked(State &st, bool force) {
	const auto now = QDateTime::currentMSecsSinceEpoch();
	if (!force && st.loaded && (now - st.lastCheckMs) < kReloadIntervalMs) {
		return;
	}
	st.lastCheckMs = now;
	const auto path = ConfigPath();
	QFileInfo fi(path);
	if (!fi.exists()) {
		st.loaded = true;
		return;
	}
	const auto mtime = fi.lastModified().toMSecsSinceEpoch();
	if (!force && st.loaded && mtime == st.lastMtimeMs) {
		return;
	}
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		st.loaded = true;
		return;
	}
	QJsonParseError err;
	const auto doc = QJsonDocument::fromJson(f.readAll(), &err);
	if (err.error != QJsonParseError::NoError || !doc.isObject()) {
		st.loaded = true;
		return;
	}
	const auto obj = doc.object();
	Config c;
	c.enabled = obj.value(u"enabled"_q).toBool(true);
	c.rightAlignRelayed = obj.value(u"right_align_relayed"_q).toBool(true);
	c.showAltNameInBubble = obj.value(u"show_alt_name"_q).toBool(true);
	c.aggregateReplies = obj.value(u"aggregate_replies"_q).toBool(false);
	for (const auto &v : obj.value(u"excluded_user_ids"_q).toArray()) {
		const auto id = static_cast<uint64>(v.toVariant().toULongLong());
		if (id && !c.excludedUserIds.contains(id)) {
			c.excludedUserIds.push_back(id);
		}
	}
	const auto chatAccObj = obj.value(u"chat_account"_q).toObject();
	for (auto it = chatAccObj.begin(); it != chatAccObj.end(); ++it) {
		const auto parts = it.key().split(':');
		if (parts.size() == 2) {
			bool ok1 = false, ok2 = false;
			const auto viewerUid = parts[0].toULongLong(&ok1);
			const auto chatBare = parts[1].toULongLong(&ok2);
			const auto targetUid = static_cast<uint64>(it.value().toVariant().toULongLong());
			if (ok1 && ok2 && viewerUid && chatBare && targetUid) {
				c.chatAccount[{ viewerUid, chatBare }] = targetUid;
			}
		}
	}
	// Migrate legacy chat_mode entries if chat_account is empty.
	if (c.chatAccount.empty()) {
		const auto legacyMain = static_cast<uint64>(obj.value(u"main_user_id"_q).toVariant().toULongLong());
		const auto legacyAlt = static_cast<uint64>(obj.value(u"alt_user_id"_q).toVariant().toULongLong());
		if (legacyMain && legacyAlt && legacyMain != legacyAlt) {
			const auto chatModeObj = obj.value(u"chat_mode"_q).toObject();
			for (auto it = chatModeObj.begin(); it != chatModeObj.end(); ++it) {
				bool ok = false;
				const auto id = it.key().toULongLong(&ok);
				if (ok && id) {
					const auto modeStr = it.value().toString();
					if (modeStr == u"alt"_q) {
						c.chatAccount[{ legacyMain, id }] = legacyAlt;
					} else if (modeStr == u"main"_q) {
						c.chatAccount[{ legacyMain, id }] = legacyMain;
					}
				}
			}
		}
	}
	for (const auto &v : obj.value(u"exclude_groups"_q).toArray()) {
		const auto id = static_cast<uint64>(v.toVariant().toULongLong());
		if (id) {
			c.excludeGroups.push_back(id);
		}
	}
	st.cfg = std::move(c);
	st.lastMtimeMs = mtime;
	st.loaded = true;
}

void SaveConfigLocked(State &st) {
	const auto path = ConfigPath();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QJsonObject obj;
	obj.insert(u"enabled"_q, st.cfg.enabled);
	obj.insert(u"right_align_relayed"_q, st.cfg.rightAlignRelayed);
	obj.insert(u"show_alt_name"_q, st.cfg.showAltNameInBubble);
	obj.insert(u"aggregate_replies"_q, st.cfg.aggregateReplies);
	QJsonArray excluded;
	for (const auto id : st.cfg.excludedUserIds) {
		excluded.push_back(QJsonValue::fromVariant(qulonglong(id)));
	}
	obj.insert(u"excluded_user_ids"_q, excluded);
	QJsonObject chatAccObj;
	for (const auto &[key, targetUid] : st.cfg.chatAccount) {
		chatAccObj.insert(
			u"%1:%2"_q.arg(key.first).arg(key.second),
			QJsonValue::fromVariant(qulonglong(targetUid)));
	}
	obj.insert(u"chat_account"_q, chatAccObj);
	QJsonArray excl;
	for (const auto id : st.cfg.excludeGroups) {
		excl.push_back(QJsonValue::fromVariant(qulonglong(id)));
	}
	obj.insert(u"exclude_groups"_q, excl);

	QSaveFile sf(path);
	if (sf.open(QIODevice::WriteOnly)) {
		sf.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
		if (sf.commit()) {
			st.lastMtimeMs = QFileInfo(path).lastModified().toMSecsSinceEpoch();
		}
	}
}

QString PublicUsername(ChannelData *ch) {
	if (!ch) {
		return QString();
	}
	if (const auto u = ch->username(); !u.isEmpty()) {
		return u;
	}
	for (const auto &u : ch->usernames()) {
		if (!u.isEmpty()) {
			return u;
		}
	}
	return QString();
}

enum class AltChatState {
	Ok,
	Missing,
	Banned,
	JoinToSend,
	JoinRequest,
	Forum,
};

AltChatState CheckAltChannel(ChannelData *ch, bool checkSend) {
	if (!ch) {
		return AltChatState::Missing;
	}
	if (ch->isForbidden()) {
		return AltChatState::Banned;
	}
	if (!ch->accessHash() || !ch->isLoaded()) {
		return AltChatState::Missing;
	}
	if (ch->isBroadcast()) {
		return (!checkSend || ch->canPostMessages())
			? AltChatState::Ok
			: AltChatState::Banned;
	}
	if (checkSend && !ch->amIn()) {
		if (ch->joinToWrite()) {
			return (ch->flags() & ChannelDataFlag::RequestToJoin)
				? AltChatState::JoinRequest
				: AltChatState::JoinToSend;
		}
		if (ch->isForum()) {
			return AltChatState::Forum;
		}
	}
	return AltChatState::Ok;
}

QString FormatError(const QString &code) {
	static const QRegularExpression kWaitRe(u"^(FLOOD_WAIT|SLOWMODE_WAIT)_(\\d+)$"_q);
	const auto m = kWaitRe.match(code);
	if (m.hasMatch()) {
		const auto kind = m.captured(1);
		const auto secs = m.captured(2);
		return (kind == u"SLOWMODE_WAIT"_q)
			? tr::ayu_CommentRelayErrSlowmode(tr::now, lt_seconds, secs, lt_code, code)
			: tr::ayu_CommentRelayErrFlood(tr::now, lt_seconds, secs, lt_code, code);
	}
	if (code == u"banned"_q || code == u"USER_BANNED_IN_CHANNEL"_q) {
		return tr::ayu_CommentRelayErrBanned(tr::now, lt_code, code);
	}
	if (code == u"join_to_send"_q || code == u"CHAT_GUEST_SEND_FORBIDDEN"_q) {
		return tr::ayu_CommentRelayErrJoinRequired(tr::now, lt_code, code);
	}
	if (code == u"join_request"_q || code == u"INVITE_REQUEST_SENT"_q) {
		return tr::ayu_CommentRelayErrJoinRequest(tr::now, lt_code, code);
	}
	if (code == u"forum"_q) {
		return tr::ayu_CommentRelayErrForum(tr::now);
	}
	if (code == u"CHANNEL_PRIVATE"_q) {
		return tr::ayu_CommentRelayErrPrivate(tr::now);
	}
	if (code == u"USERNAME_NOT_OCCUPIED"_q || code == u"MSG_ID_INVALID"_q) {
		return tr::ayu_CommentRelayErrNotFound(tr::now, lt_code, code);
	}
	return tr::ayu_CommentRelayErrGeneric(tr::now, lt_code, code);
}

TextWithTags StripMentionNameTags(const TextWithTags &input) {
	TextWithTags out;
	out.text = input.text;
	out.tags.reserve(input.tags.size());
	for (const auto &tag : input.tags) {
		if (!tag.id.startsWith(TextUtilities::kMentionTagStart)) {
			out.tags.push_back(tag);
		}
	}
	return out;
}

OriginInfo ExtractOrigin(ChannelData *mainCh, MsgId topicRootId) {
	OriginInfo info;
	if (!mainCh) {
		return info;
	}
	info.discUsername = PublicUsername(mainCh);
	if (const auto linked = mainCh->discussionLink()) {
		info.origChannel = peerToChannel(linked->id);
		info.origUsername = PublicUsername(linked);
	}
	if (topicRootId > 0) {
		if (const auto rootItem = mainCh->owner().message(mainCh->id, topicRootId)) {
			if (const auto fwd = rootItem->Get<HistoryMessageForwarded>()) {
				if (fwd->savedFromPeer && fwd->savedFromPeer->isChannel()) {
					const auto origCh = fwd->savedFromPeer->asChannel();
					if (!info.origChannel) {
						info.origChannel = peerToChannel(origCh->id);
					}
					if (info.origUsername.isEmpty()) {
						info.origUsername = PublicUsername(origCh);
					}
				}
				if (fwd->savedFromMsgId > 0) {
					info.origMsgId = fwd->savedFromMsgId;
				}
			}
		}
	}
	auto &st = GetState();
	std::lock_guard<std::mutex> lock(st.mutex);
	const auto bare = peerToChannel(mainCh->id).bare;
	auto &cached = st.origins[bare];
	if (info.origChannel.bare) {
		cached.origChannel = info.origChannel;
	} else {
		info.origChannel = cached.origChannel;
	}
	if (info.origMsgId > 0) {
		cached.origMsgId = info.origMsgId;
	} else {
		info.origMsgId = cached.origMsgId;
	}
	if (!info.discUsername.isEmpty()) {
		cached.discUsername = info.discUsername;
	} else {
		info.discUsername = cached.discUsername;
	}
	if (!info.origUsername.isEmpty()) {
		cached.origUsername = info.origUsername;
	} else {
		info.origUsername = cached.origUsername;
	}
	return info;
}

void FinishResolve(
		uint64 altUserId,
		uint64 discBare,
		bool ok,
		const QString &code,
		const QString &path) {
	const auto key = std::make_pair(altUserId, discBare);
	std::vector<std::function<void(bool, const QString &)>> cbs;
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		const auto it = st.inflight.find(key);
		if (it != st.inflight.end()) {
			cbs = std::move(it->second.callbacks);
			st.inflight.erase(it);
		}
		const auto nowSec = QDateTime::currentSecsSinceEpoch();
		if (ok) {
			st.negCache.erase(key);
		} else if (!code.isEmpty()) {
			static const QRegularExpression kFloodRe(u"^FLOOD_WAIT_(\\d+)$"_q);
			const auto fm = kFloodRe.match(code);
			if (fm.hasMatch()) {
				const auto waitSec = std::min(fm.captured(1).toInt(), kMaxFloodWaitSec);
				st.floodUntilSec = std::max(st.floodUntilSec, nowSec + std::max(1, waitSec));
			} else if (code == u"USERNAME_NOT_OCCUPIED"_q
				|| code == u"USERNAME_INVALID"_q
				|| code == u"CHANNEL_PRIVATE"_q
				|| code == u"MSG_ID_INVALID"_q) {
				st.negCache[key] = { nowSec + kNegCacheSec, code };
			}
		}
	}
	AppendLog(u"resolve[%1] %2 #%3%4"_q.arg(
		path,
		ok ? u"ok"_q : u"fail"_q,
		QString::number(discBare),
		ok ? QString() : (u" "_q + code)));
	for (auto &cb : cbs) {
		cb(ok, code);
	}
}

void ResolveAltChannel(
		not_null<Main::Session*> altSession,
		ChannelId discId,
		const OriginInfo &origin,
		std::function<void(bool, const QString &)> callback) {
	const auto altUserId = altSession->userId().bare;
	const auto discBare = discId.bare;
	const auto key = std::make_pair(altUserId, discBare);
	const auto nowSec = QDateTime::currentSecsSinceEpoch();
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		if (nowSec < st.floodUntilSec) {
			const auto rem = std::max<qint64>(1, st.floodUntilSec - nowSec);
			callback(false, u"FLOOD_WAIT_%1"_q.arg(rem));
			return;
		}
		if (const auto it = st.negCache.find(key); it != st.negCache.end()) {
			if (nowSec < it->second.first) {
				callback(false, it->second.second);
				return;
			}
			st.negCache.erase(it);
		}
		auto &entry = st.inflight[key];
		const auto already = !entry.callbacks.empty();
		entry.callbacks.push_back(std::move(callback));
		if (already) {
			return;
		}
	}

	const auto checkNow = [=](const QString &path, bool &handled) {
		const auto ch = altSession->data().channelLoaded(discId);
		const auto state = CheckAltChannel(ch, true);
		if (state == AltChatState::Ok) {
			handled = true;
			FinishResolve(altUserId, discBare, true, QString(), path);
		} else if (state == AltChatState::Banned) {
			handled = true;
			FinishResolve(altUserId, discBare, false, u"banned"_q, path);
		} else if (state == AltChatState::JoinToSend) {
			handled = true;
			FinishResolve(altUserId, discBare, false, u"join_to_send"_q, path);
		} else if (state == AltChatState::JoinRequest) {
			handled = true;
			FinishResolve(altUserId, discBare, false, u"join_request"_q, path);
		} else if (state == AltChatState::Forum) {
			handled = true;
			FinishResolve(altUserId, discBare, false, u"forum"_q, path);
		}
	};

	const auto runB2 = [=] {
		const auto origCh = origin.origChannel.bare
			? altSession->data().channelLoaded(origin.origChannel)
			: nullptr;
		if (!origCh || origin.origMsgId <= 0) {
			FinishResolve(altUserId, discBare, false, u"CHANNEL_INVALID"_q, u"B1"_q);
			return;
		}
		altSession->api().request(MTPmessages_GetDiscussionMessage(
			origCh->input(),
			MTP_int(origin.origMsgId)
		)).done([=](const MTPmessages_DiscussionMessage &res) {
			res.match([&](const MTPDmessages_discussionMessage &d) {
				altSession->data().processUsers(d.vusers());
				altSession->data().processChats(d.vchats());
			});
			bool handled = false;
			checkNow(u"B2"_q, handled);
			if (!handled) {
				FinishResolve(altUserId, discBare, false, u"CHANNEL_INVALID"_q, u"B2"_q);
			}
		}).fail([=](const MTP::Error &err) {
			FinishResolve(altUserId, discBare, false, err.type(), u"B2"_q);
		}).send();
	};

	const auto runB1 = [=] {
		const auto origCh = origin.origChannel.bare
			? altSession->data().channelLoaded(origin.origChannel)
			: nullptr;
		if (!origCh) {
			FinishResolve(altUserId, discBare, false, u"CHANNEL_PRIVATE"_q, u"B0"_q);
			return;
		}
		altSession->api().request(MTPchannels_GetFullChannel(
			origCh->inputChannel()
		)).done([=](const MTPmessages_ChatFull &res) {
			res.match([&](const MTPDmessages_chatFull &d) {
				altSession->data().processUsers(d.vusers());
				altSession->data().processChats(d.vchats());
			});
			bool handled = false;
			checkNow(u"B1"_q, handled);
			if (!handled) {
				runB2();
			}
		}).fail([=](const MTP::Error &err) {
			if (err.type().startsWith(u"FLOOD_WAIT_"_q) || origin.origMsgId <= 0) {
				FinishResolve(altUserId, discBare, false, err.type(), u"B1"_q);
			} else {
				runB2();
			}
		}).send();
	};

	const auto runB = [=] {
		if (!origin.origChannel.bare) {
			FinishResolve(altUserId, discBare, false, u"CHANNEL_PRIVATE"_q, u"B0"_q);
			return;
		}
		const auto existingOrig = altSession->data().channelLoaded(origin.origChannel);
		if (CheckAltChannel(existingOrig, false) == AltChatState::Ok) {
			runB1();
			return;
		}
		if (origin.origUsername.isEmpty()) {
			FinishResolve(altUserId, discBare, false, u"CHANNEL_PRIVATE"_q, u"B0"_q);
			return;
		}
		altSession->api().request(MTPcontacts_ResolveUsername(
			MTP_flags(0),
			MTP_string(origin.origUsername),
			MTP_string()
		)).done([=](const MTPcontacts_ResolvedPeer &res) {
			res.match([&](const MTPDcontacts_resolvedPeer &d) {
				altSession->data().processUsers(d.vusers());
				altSession->data().processChats(d.vchats());
			});
			const auto resolvedOrig = altSession->data().channelLoaded(origin.origChannel);
			if (CheckAltChannel(resolvedOrig, false) == AltChatState::Ok) {
				runB1();
			} else {
				FinishResolve(altUserId, discBare, false, u"CHANNEL_INVALID"_q, u"B0"_q);
			}
		}).fail([=](const MTP::Error &err) {
			FinishResolve(altUserId, discBare, false, err.type(), u"B0"_q);
		}).send();
	};

	if (!origin.discUsername.isEmpty()) {
		altSession->api().request(MTPcontacts_ResolveUsername(
			MTP_flags(0),
			MTP_string(origin.discUsername),
			MTP_string()
		)).done([=](const MTPcontacts_ResolvedPeer &res) {
			res.match([&](const MTPDcontacts_resolvedPeer &d) {
				altSession->data().processUsers(d.vusers());
				altSession->data().processChats(d.vchats());
			});
			bool handled = false;
			checkNow(u"A"_q, handled);
			if (!handled) {
				runB();
			}
		}).fail([=](const MTP::Error &err) {
			if (!err.type().startsWith(u"FLOOD_WAIT_"_q) && origin.origChannel.bare) {
				runB();
			} else {
				FinishResolve(altUserId, discBare, false, err.type(), u"A"_q);
			}
		}).send();
	} else {
		runB();
	}
}

Api::SendAction MakeAltAction(
		not_null<Main::Session*> altSession,
		not_null<ChannelData*> altChannel,
		const FullReplyTo &origReplyTo,
		const Api::SendOptions &origOptions) {
	const auto altHistory = altSession->data().history(altChannel);
	Api::SendAction altAction(altHistory);
	altAction.options = origOptions;
	altAction.options.sendAs = altSession->sendAsPeers().shouldChooseNative(
		{ altChannel, Main::SendAsType::Message })
		? altSession->sendAsPeers().resolveChosen(altChannel).get()
		: nullptr;
	altAction.clearDraft = false;
	altAction.replyTo = origReplyTo;
	return altAction;
}

std::vector<not_null<Main::Session*>> ListEligibleSessions(
		const Config &cfg,
		uint64 preferFirstUid = 0) {
	std::vector<not_null<Main::Session*>> result;
	if (preferFirstUid) {
		if (const auto s = getSession(static_cast<ID>(preferFirstUid))) {
			result.push_back(s);
		}
	}
	for (const auto &[index, account] : Core::App().domain().accounts()) {
		if (const auto s = account->maybeSession()) {
			const auto uid = s->userId().bare;
			if (uid == preferFirstUid || cfg.excludedUserIds.contains(uid)) {
				continue;
			}
			result.push_back(s);
		}
	}
	return result;
}

bool IsEligibleOtherUser(
		const Config &cfg,
		uint64 viewerUid,
		uint64 candidateUid) {
	if (!candidateUid
		|| candidateUid == viewerUid
		|| cfg.excludedUserIds.contains(candidateUid)) {
		return false;
	}
	return getSession(static_cast<ID>(candidateUid)) != nullptr;
}

bool CanSessionSendInChannel(
		not_null<Main::Session*> session,
		not_null<ChannelData*> viewerChannel) {
	if (session == &viewerChannel->session()) {
		return viewerChannel->isBroadcast()
			? viewerChannel->canPostMessages()
			: (viewerChannel->amIn() || Data::CanSendAnything(viewerChannel));
	}
	const auto discId = peerToChannel(viewerChannel->id);
	const auto altCh = session->data().channelLoaded(discId);
	if (!altCh || CheckAltChannel(altCh, false) != AltChatState::Ok) {
		return viewerChannel->isMegagroup()
			&& !viewerChannel->joinToWrite()
			&& Data::CanSendAnything(viewerChannel);
	}
	if (viewerChannel->isBroadcast()) {
		return altCh->canPostMessages();
	}
	return altCh->amIn()
		|| (!altCh->joinToWrite() && Data::CanSendAnything(altCh));
}

bool IsSupportedChannel(ChannelData *channel, const Config &cfg) {
	if (!channel || channel->isMonoforum()) {
		return false;
	}
	if (cfg.excludeGroups.contains(peerToChannel(channel->id).bare)) {
		return false;
	}
	if (channel->isMegagroup()) {
		return true;
	}
	if (channel->isBroadcast()) {
		if (!channel->addsSignature() && !channel->signatureProfiles()) {
			return false;
		}
		const auto viewerUid = channel->session().userId().bare;
		for (const auto session : ListEligibleSessions(cfg, viewerUid)) {
			if (CanSessionSendInChannel(session, channel)) {
				return true;
			}
		}
	}
	return false;
}

uint64 ResolveActiveSenderUserId(
		ChannelData *channel,
		MsgId topicRootId,
		const Config &cfg) {
	if (!channel || !cfg.enabled || !IsSupportedChannel(channel, cfg)) {
		return 0;
	}
	const auto viewerSession = &channel->session();
	const auto viewerUid = viewerSession->userId().bare;
	const auto bare = peerToChannel(channel->id).bare;
	const auto viewerCanSend = CanSessionSendInChannel(viewerSession, channel);

	if (const auto it = cfg.chatAccount.find({ viewerUid, bare });
			it != cfg.chatAccount.end()) {
		const auto chosenUid = it->second;
		if (chosenUid == viewerUid) {
			if (viewerCanSend) {
				return viewerUid;
			}
		} else if (!cfg.excludedUserIds.contains(chosenUid)) {
			if (const auto s = getSession(static_cast<ID>(chosenUid))) {
				if (CanSessionSendInChannel(s, channel)) {
					return chosenUid;
				}
			}
		}
	}

	if (viewerCanSend) {
		return viewerUid;
	}

	for (const auto s : ListEligibleSessions(cfg, viewerUid)) {
		if (s != viewerSession && CanSessionSendInChannel(s, channel)) {
			return s->userId().bare;
		}
	}
	return 0;
}

bool WithAltChannel(
		not_null<ChannelData*> mainChannel,
		MsgId topicRootId,
		const QString &logLabel,
		Fn<void(not_null<Main::Session*>, not_null<ChannelData*>)> onReady,
		Fn<void(const QString &)> onError = nullptr,
		uint64 explicitAltUserId = 0) {
	const auto cfg = GetConfig();
	const auto fail = [&](const QString &msg) {
		Ui::Toast::Show(u"Account Relay: "_q + msg);
		if (onError) {
			onError(msg);
		}
	};
	const auto altUserId = explicitAltUserId
		? explicitAltUserId
		: ResolveActiveSenderUserId(mainChannel, topicRootId, cfg);
	if (!altUserId || altUserId == mainChannel->session().userId().bare) {
		return false;
	}
	const auto altSession = getSession(static_cast<ID>(altUserId));
	if (!altSession) {
		fail(tr::ayu_CommentRelayErrSessionUnavailable(tr::now));
		return true;
	}
	const auto discId = peerToChannel(mainChannel->id);
	const auto altChannel = altSession->data().channelLoaded(discId);
	const auto state = CheckAltChannel(altChannel, true);
	if (state == AltChatState::Ok) {
		AppendLog(u"%1 #%2"_q.arg(logLabel).arg(discId.bare));
		onReady(altSession, altChannel);
		return true;
	}
	if (state == AltChatState::Banned) {
		fail(FormatError(u"banned"_q));
		AppendLog(u"blocked banned #%1"_q.arg(discId.bare));
		return true;
	}
	if (state == AltChatState::JoinToSend) {
		fail(FormatError(u"join_to_send"_q));
		AppendLog(u"blocked join_to_send #%1"_q.arg(discId.bare));
		return true;
	}
	if (state == AltChatState::JoinRequest) {
		fail(FormatError(u"join_request"_q));
		AppendLog(u"blocked join_request #%1"_q.arg(discId.bare));
		return true;
	}
	if (state == AltChatState::Forum) {
		fail(FormatError(u"forum"_q));
		AppendLog(u"blocked forum #%1"_q.arg(discId.bare));
		return true;
	}
	const auto origin = ExtractOrigin(mainChannel, topicRootId);
	const auto altHasOrig = origin.origChannel.bare
		&& CheckAltChannel(altSession->data().channelLoaded(origin.origChannel), false) == AltChatState::Ok;
	if (origin.discUsername.isEmpty() && origin.origUsername.isEmpty() && !altHasOrig) {
		fail(FormatError(u"CHANNEL_PRIVATE"_q));
		AppendLog(u"blocked private #%1"_q.arg(discId.bare));
		return true;
	}
	AppendLog(u"%1 (async resolve) #%2"_q.arg(logLabel).arg(discId.bare));
	ResolveAltChannel(
		altSession,
		discId,
		origin,
		[=](bool ok, const QString &code) {
			if (!ok) {
				fail(FormatError(code));
				return;
			}
			const auto liveAlt = getSession(static_cast<ID>(altUserId));
			const auto liveCh = liveAlt ? liveAlt->data().channelLoaded(discId) : nullptr;
			if (!liveAlt || !liveCh) {
				fail(tr::ayu_CommentRelayErrSessionUnavailable(tr::now));
				return;
			}
			onReady(liveAlt, liveCh);
		});
	return true;
}

void SendViaAlt(
		not_null<Main::Session*> altSession,
		not_null<ChannelData*> altChannel,
		const TextWithTags &cleanedText,
		const FullReplyTo &origReplyTo,
		const Api::SendOptions &origOptions,
		const Data::WebPageDraft &webPage) {
	Api::MessageToSend altMessage(
		MakeAltAction(altSession, altChannel, origReplyTo, origOptions));
	altMessage.textWithTags = cleanedText;
	altMessage.webPage = webPage;
	altSession->api().sendMessage(std::move(altMessage));
}

bool HasRealPremium(not_null<Main::Session*> session) {
	return bool(session->user()->flags() & UserDataFlag::Premium);
}

void SendReactionViaAlt(
		not_null<Main::Session*> altSession,
		not_null<ChannelData*> altChannel,
		MsgId msgId,
		std::vector<Data::ReactionId> chosen,
		bool addToRecent) {
	QVector<MTPReaction> mtpReactions;
	for (const auto &r : chosen) {
		if (!r.paid()) {
			mtpReactions.push_back(Data::ReactionToMTP(r));
		}
	}
	using Flag = MTPmessages_SendReaction::Flag;
	const auto flags = (mtpReactions.isEmpty() ? Flag(0) : Flag::f_reaction)
		| (addToRecent ? Flag::f_add_to_recent : Flag(0));
	const auto discBare = peerToChannel(altChannel->id).bare;
	const auto altUserId = altSession->userId().bare;
	altSession->api().request(MTPmessages_SendReaction(
		MTP_flags(flags),
		altChannel->input(),
		MTP_int(msgId),
		MTP_vector<MTPReaction>(mtpReactions)
	)).done([=](const MTPUpdates &result) {
		if (const auto liveAlt = getSession(static_cast<ID>(altUserId))) {
			liveAlt->api().applyUpdates(result);
		}
	}).fail([=](const MTP::Error &err) {
		{
			auto &st = GetState();
			std::lock_guard<std::mutex> lock(st.mutex);
			st.pendingReactionUntilMs.erase(std::make_pair(discBare, msgId.bare));
		}
		Ui::Toast::Show(u"Account Relay: "_q + FormatError(err.type()));
	}).send();
}

} // namespace

Config GetConfig() {
	auto &st = GetState();
	std::lock_guard<std::mutex> lock(st.mutex);
	LoadConfigLocked(st, false);
	return st.cfg;
}

void ClearAggregatedRepliesForAllAccounts();
void SyncAggregatedRepliesForAllAccounts();

void SetConfig(const Config &cfg) {
	auto &st = GetState();
	auto wasAggregating = false;
	auto nowAggregating = false;
	{
		std::lock_guard<std::mutex> lock(st.mutex);
		wasAggregating = st.cfg.enabled && st.cfg.aggregateReplies;
		st.cfg = cfg;
		nowAggregating = st.cfg.enabled && st.cfg.aggregateReplies;
		st.loaded = true;
		SaveConfigLocked(st);
	}
	st.updates.fire({});
	if (wasAggregating && !nowAggregating) {
		ClearAggregatedRepliesForAllAccounts();
	} else if (!wasAggregating && nowAggregating) {
		SyncAggregatedRepliesForAllAccounts();
	}
}

rpl::producer<> ConfigUpdates() {
	return GetState().updates.events();
}

bool IsActive() {
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return false;
	}
	int eligibleCount = 0;
	for (const auto &[index, account] : Core::App().domain().accounts()) {
		if (const auto s = account->maybeSession()) {
			if (!cfg.excludedUserIds.contains(s->userId().bare)) {
				++eligibleCount;
			}
		}
	}
	return eligibleCount >= 2;
}

bool IsTargetChannel(ChannelData *channel, MsgId topicRootId) {
	if (!channel) {
		return false;
	}
	const auto cfg = GetConfig();
	const auto activeUid = ResolveActiveSenderUserId(channel, topicRootId, cfg);
	return activeUid != 0 && activeUid != channel->session().userId().bare;
}

bool ShouldBypassJoinToSend(ChannelData *channel, MsgId topicRootId) {
	return IsTargetChannel(channel, topicRootId);
}

ChannelData *ResolveAltChannelForUi(
		ChannelData *mainChannel,
		MsgId topicRootId,
		Fn<void()> onResolved) {
	const auto cfg = GetConfig();
	if (!mainChannel || !cfg.enabled || !IsSupportedChannel(mainChannel, cfg)) {
		return nullptr;
	}
	const auto activeUid = ResolveActiveSenderUserId(mainChannel, topicRootId, cfg);
	const auto viewerUid = mainChannel->session().userId().bare;
	if (!activeUid || activeUid == viewerUid) {
		return nullptr;
	}
	const auto altSession = getSession(static_cast<ID>(activeUid));
	if (!altSession) {
		return nullptr;
	}
	const auto discId = peerToChannel(mainChannel->id);
	const auto altChannel = altSession->data().channelLoaded(discId);
	if (altChannel && CheckAltChannel(altChannel, false) == AltChatState::Ok) {
		return altChannel;
	}
	if (!onResolved) {
		return nullptr;
	}
	const auto origin = ExtractOrigin(mainChannel, topicRootId);
	const auto altHasOrig = origin.origChannel.bare
		&& (CheckAltChannel(
			altSession->data().channelLoaded(origin.origChannel),
			false) == AltChatState::Ok);
	if (origin.discUsername.isEmpty()
		&& origin.origUsername.isEmpty()
		&& !altHasOrig) {
		return nullptr;
	}
	ResolveAltChannel(
		altSession,
		discId,
		origin,
		[cb = std::move(onResolved)](bool ok, const QString &) {
			if (ok && cb) {
				cb();
			}
		});
	return nullptr;
}

bool AllAccountsNeedJoin(
		ChannelData *mainChannel,
		MsgId topicRootId,
		Fn<void()> onStateChanged) {
	const auto cfg = GetConfig();
	if (!mainChannel
		|| !mainChannel->isMegagroup()
		|| !cfg.enabled
		|| !IsSupportedChannel(mainChannel, cfg)) {
		return false;
	}
	const auto viewerSession = &mainChannel->session();
	const auto viewerUid = viewerSession->userId().bare;
	if (CanSessionSendInChannel(viewerSession, mainChannel)) {
		return false;
	}
	const auto discId = peerToChannel(mainChannel->id);
	const auto origin = onStateChanged
		? ExtractOrigin(mainChannel, topicRootId)
		: OriginInfo();
	bool anyCanSend = false;
	for (const auto session : ListEligibleSessions(cfg, viewerUid)) {
		if (session == viewerSession) {
			continue;
		}
		if (CanSessionSendInChannel(session, mainChannel)) {
			anyCanSend = true;
			break;
		}
		if (onStateChanged && !session->data().channelLoaded(discId)) {
			const auto altHasOrig = origin.origChannel.bare
				&& (CheckAltChannel(
					session->data().channelLoaded(origin.origChannel),
					false) == AltChatState::Ok);
			if (!origin.discUsername.isEmpty()
				|| !origin.origUsername.isEmpty()
				|| altHasOrig) {
				ResolveAltChannel(
					session,
					discId,
					origin,
					[cb = onStateChanged](bool ok, const QString &) {
						if (ok && cb) {
							cb();
						}
					});
			}
		}
	}
	return !anyCanSend;
}

bool AccountNeedsJoin(
		not_null<PeerData*> targetPeer,
		not_null<PeerData*> sendAsPeer) {
	const auto channel = targetPeer->asChannel();
	if (!channel || !channel->isMegagroup()) {
		return false;
	}
	const auto session = &sendAsPeer->session();
	if (session == &channel->session()) {
		return !channel->amIn()
			&& (channel->joinToWrite() || !Data::CanSendAnything(channel));
	}
	const auto altCh = session->data().channelLoaded(peerToChannel(channel->id));
	if (!altCh) {
		return channel->joinToWrite() || !Data::CanSendAnything(channel);
	}
	return !altCh->amIn()
		&& (altCh->joinToWrite() || !Data::CanSendAnything(altCh));
}

bool IsAccountAnonymousAdmin(
		not_null<PeerData*> targetPeer,
		not_null<PeerData*> sendAsPeer) {
	const auto channel = targetPeer->asChannel();
	if (!channel || !channel->isMegagroup()) {
		return false;
	}
	const auto session = &sendAsPeer->session();
	if (session == &channel->session()) {
		return channel->amAnonymous();
	}
	const auto altCh = session->data().channelLoaded(peerToChannel(channel->id));
	return altCh && altCh->amAnonymous();
}

bool IsActiveSenderAnonymous(ChannelData *channel, MsgId topicRootId) {
	if (!channel || !channel->isMegagroup()) {
		return false;
	}
	const auto cfg = GetConfig();
	const auto activeUid = ResolveActiveSenderUserId(channel, topicRootId, cfg);
	if (!activeUid || activeUid == channel->session().userId().bare) {
		return channel->amAnonymous();
	}
	const auto altSession = getSession(static_cast<ID>(activeUid));
	if (!altSession) {
		return false;
	}
	const auto altCh = altSession->data().channelLoaded(peerToChannel(channel->id));
	return altCh && altCh->amAnonymous();
}

void JoinAsAccount(
		not_null<ChannelData*> mainChannel,
		not_null<PeerData*> sendAsPeer,
		MsgId topicRootId,
		Fn<void()> onDone) {
	const auto viewerUid = mainChannel->session().userId().bare;
	const auto targetSession = &sendAsPeer->session();
	const auto targetUid = targetSession->userId().bare;
	const auto discId = peerToChannel(mainChannel->id);

	const auto markAndNotify = [=] {
		auto nextCfg = GetConfig();
		nextCfg.chatAccount[{ viewerUid, discId.bare }] = targetUid;
		SetConfig(nextCfg);
		if (onDone) {
			onDone();
		}
	};

	const auto doJoin = [=](
			not_null<Main::Session*> liveSession,
			not_null<ChannelData*> liveChannel) {
		if (liveChannel->amIn()) {
			markAndNotify();
			return;
		}
		const auto lifetime = std::make_shared<rpl::lifetime>();
		liveSession->changes().peerUpdates(
			liveChannel,
			Data::PeerUpdate::Flag::ChannelAmIn
		) | rpl::take(1) | rpl::on_next([=](const Data::PeerUpdate &) {
			markAndNotify();
			lifetime->destroy();
		}, *lifetime);
		liveSession->api().joinChannel(liveChannel);
	};

	if (targetSession == &mainChannel->session()) {
		doJoin(targetSession, mainChannel);
		return;
	}
	if (const auto altChannel = targetSession->data().channelLoaded(discId);
			altChannel && CheckAltChannel(altChannel, false) == AltChatState::Ok) {
		doJoin(targetSession, altChannel);
		return;
	}
	ResolveAltChannel(
		targetSession,
		discId,
		ExtractOrigin(mainChannel, topicRootId),
		[=](bool ok, const QString &code) {
			const auto liveAlt = getSession(static_cast<ID>(targetUid));
			const auto liveCh = liveAlt
				? liveAlt->data().channelLoaded(discId)
				: nullptr;
			if (liveAlt && liveCh && CheckAltChannel(liveCh, false) == AltChatState::Ok) {
				doJoin(liveAlt, liveCh);
				return;
			}
			if (!ok) {
				Ui::Toast::Show(u"Account Relay: "_q + FormatError(code));
			} else {
				Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrSessionUnavailable(tr::now));
			}
		});
}

bool ShouldShowMergedSendAs(not_null<PeerData*> peer) {
	const auto channel = peer->asChannel();
	if (!channel) {
		return false;
	}
	const auto cfg = GetConfig();
	if (!cfg.enabled || !IsSupportedChannel(channel, cfg)) {
		return false;
	}
	const auto viewerUid = peer->session().userId().bare;
	return ListEligibleSessions(cfg, viewerUid).size() >= 2;
}

std::vector<Main::SendAsPeer> BuildSendAsList(
		not_null<PeerData*> peer,
		const std::vector<Main::SendAsPeer> &nativeList) {
	if (!ShouldShowMergedSendAs(peer)) {
		return nativeList;
	}
	const auto channel = peer->asChannel();
	const auto cfg = GetConfig();
	const auto viewerSession = &peer->session();
	const auto viewerUid = viewerSession->userId().bare;
	const auto discId = peerToChannel(channel->id);

	std::vector<Main::SendAsPeer> result;
	const auto pushUnique = [&](const Main::SendAsPeer &entry) {
		for (const auto &existing : result) {
			if (existing.peer->id == entry.peer->id) {
				return;
			}
		}
		result.push_back(entry);
	};

	// Current viewer account first.
	const auto viewerCanSend = CanSessionSendInChannel(viewerSession, channel);
	if (viewerCanSend) {
		pushUnique({
			.peer = viewerSession->user(),
			.premiumRequired = false,
		});
		for (const auto &entry : nativeList) {
			if (channel->amAnonymous() && entry.peer == channel) {
				continue;
			}
			pushUnique(entry);
		}
	} else if (channel->isMegagroup()) {
		pushUnique({
			.peer = viewerSession->user(),
			.premiumRequired = false,
		});
	}

	// All other eligible logged-in accounts.
	for (const auto altSession : ListEligibleSessions(cfg, viewerUid)) {
		if (altSession == viewerSession) {
			continue;
		}
		const auto altChannel = altSession->data().channelLoaded(discId);
		const auto altLoaded = altChannel
			&& CheckAltChannel(altChannel, false) == AltChatState::Ok;
		if (channel->isBroadcast()) {
			if (!altLoaded || !altChannel->canPostMessages()) {
				continue;
			}
		}
		if (altLoaded && CanSessionSendInChannel(altSession, channel)) {
			const auto altKey = Main::SendAsKey{ altChannel, Main::SendAsType::Message };
			altSession->sendAsPeers().refresh(altKey);
			const auto altHasRealPremium = HasRealPremium(altSession);
			const auto &altList = altSession->sendAsPeers().list(altKey);
			pushUnique({
				.peer = altSession->user(),
				.premiumRequired = false,
			});
			for (const auto &entry : altList) {
				if (altChannel->amAnonymous() && entry.peer == altChannel) {
					continue;
				}
				if (entry.premiumRequired && !altHasRealPremium) {
					continue;
				}
				pushUnique(entry);
			}
		} else if (channel->isMegagroup()) {
			const auto isPublicGroup = !PublicUsername(channel).isEmpty();
			const auto linked = channel->discussionLink();
			const auto canJoinViaLinked = linked && (
				!PublicUsername(linked).isEmpty()
				|| [&] {
					const auto altOrig = altSession->data().channelLoaded(
						peerToChannel(linked->id));
					return altOrig && altOrig->amIn();
				}());
			if (isPublicGroup || canJoinViaLinked) {
				pushUnique({
					.peer = altSession->user(),
					.premiumRequired = false,
				});
			}
		}
	}
	return result;
}

not_null<PeerData*> ResolveSendAsPeer(
		not_null<PeerData*> peer,
		const std::vector<Main::SendAsPeer> &nativeList,
		PeerId nativeChosen) {
	if (!ShouldShowMergedSendAs(peer)) {
		return Main::SendAsPeers::ResolveChosen(peer, nativeList, nativeChosen);
	}
	const auto channel = peer->asChannel();
	const auto cfg = GetConfig();
	const auto viewerSession = &peer->session();
	const auto viewerUid = viewerSession->userId().bare;
	const auto merged = BuildSendAsList(peer, nativeList);
	const auto pickFromMerged = [&](not_null<PeerData*> preferred, not_null<Main::Session*> preferredSession) -> not_null<PeerData*> {
		for (const auto &entry : merged) {
			if (entry.peer == preferred) {
				return entry.peer;
			}
		}
		for (const auto &entry : merged) {
			if (entry.peer->id == preferred->id) {
				return entry.peer;
			}
		}
		for (const auto &entry : merged) {
			if (&entry.peer->session() == preferredSession) {
				return entry.peer;
			}
		}
		return merged.empty() ? preferred : merged.front().peer;
	};

	const auto activeUid = ResolveActiveSenderUserId(channel, 0, cfg);
	if (activeUid && activeUid != viewerUid) {
		if (const auto altSession = getSession(static_cast<ID>(activeUid))) {
			const auto altChannel = altSession->data().channelLoaded(peerToChannel(channel->id));
			auto preferred = (altChannel && CheckAltChannel(altChannel, false) == AltChatState::Ok)
				? altSession->sendAsPeers().resolveChosen(altChannel)
				: static_cast<not_null<PeerData*>>(altSession->user());
			if (altChannel && altChannel->amAnonymous() && preferred == altChannel) {
				preferred = altSession->user();
			}
			return pickFromMerged(preferred, altSession);
		}
	}
	auto preferred = Main::SendAsPeers::ResolveChosen(
		peer,
		nativeList,
		nativeChosen);
	if (channel->amAnonymous() && preferred == channel) {
		preferred = viewerSession->user();
	}
	return pickFromMerged(preferred, viewerSession);
}

bool HandleSendAsSelection(
		not_null<PeerData*> peer,
		not_null<PeerData*> chosen) {
	if (!ShouldShowMergedSendAs(peer)) {
		return false;
	}
	const auto channel = peer->asChannel();
	const auto viewerUid = peer->session().userId().bare;
	const auto chosenSession = &chosen->session();
	const auto chosenUid = chosenSession->userId().bare;
	const auto bare = peerToChannel(channel->id).bare;
	const auto isOtherAccount = (chosenUid != viewerUid);

	auto nextCfg = GetConfig();
	nextCfg.chatAccount[{ viewerUid, bare }] = chosenUid;
	SetConfig(nextCfg);

	if (isOtherAccount) {
		if (const auto altChannel = chosenSession->data().channelLoaded(peerToChannel(channel->id));
				altChannel
				&& CheckAltChannel(altChannel, false) == AltChatState::Ok
				&& chosenSession->sendAsPeers().shouldChooseNative(
					{ altChannel, Main::SendAsType::Message })) {
			const auto actualChosen = (altChannel->amAnonymous() && chosen == chosenSession->user())
				? static_cast<not_null<PeerData*>>(altChannel)
				: chosen;
			chosenSession->sendAsPeers().saveChosen(altChannel, actualChosen);
		}
		return true;
	}
	return false;
}

MessageFlags RewriteFlags(
		not_null<History*> history,
		PeerId rawFrom,
		MessageFlags flags) {
	const auto cfg = GetConfig();
	if (!cfg.enabled || !cfg.rightAlignRelayed) {
		return flags;
	}
	if (!peerIsUser(rawFrom)) {
		return flags;
	}
	const auto viewerUid = history->session().userId().bare;
	const auto fromUid = peerToUser(rawFrom).bare;
	if (!IsEligibleOtherUser(cfg, viewerUid, fromUid)) {
		return flags;
	}
	if (!IsSupportedChannel(history->peer->asChannel(), cfg)) {
		return flags;
	}
	return flags | MessageFlag::Outgoing;
}

PeerId RewriteFrom(
		not_null<History*> history,
		MsgId id,
		PeerId rawFrom) {
	const auto cfg = GetConfig();
	if (!cfg.enabled || !peerIsUser(rawFrom)) {
		return rawFrom;
	}
	const auto viewerUid = history->session().userId().bare;
	const auto fromUid = peerToUser(rawFrom).bare;
	if (!IsEligibleOtherUser(cfg, viewerUid, fromUid)) {
		return rawFrom;
	}
	if (!IsSupportedChannel(history->peer->asChannel(), cfg)) {
		return rawFrom;
	}
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		st.relayedMsgs[{ history->peer->id.value, id.bare }] = fromUid;
	}
	return rawFrom;
}

bool IsRelayed(not_null<const HistoryItem*> item) {
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return false;
	}
	const auto viewerUid = item->history()->session().userId().bare;
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		const auto it = st.relayedMsgs.find({ item->history()->peer->id.value, item->id.bare });
		if (it != st.relayedMsgs.end()) {
			return IsEligibleOtherUser(cfg, viewerUid, it->second);
		}
	}
	if (const auto from = item->from()) {
		if (peerIsUser(from->id)) {
			const auto fromUid = peerToUser(from->id).bare;
			if (IsEligibleOtherUser(cfg, viewerUid, fromUid)
				&& IsSupportedChannel(item->history()->peer->asChannel(), cfg)) {
				return true;
			}
		}
	}
	return false;
}

bool ShouldRightAlign(not_null<const HistoryItem*> item) {
	if (!IsRelayed(item)) {
		return true;
	}
	return GetConfig().rightAlignRelayed;
}

bool ShouldShowAltName(not_null<const HistoryItem*> item) {
	const auto cfg = GetConfig();
	return cfg.rightAlignRelayed && cfg.showAltNameInBubble && IsRelayed(item);
}

std::optional<bool> IsRelayedMessageUnread(not_null<const HistoryItem*> item) {
	if (!IsRelayed(item)) {
		return std::nullopt;
	}
	uint64 senderUid = 0;
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		if (const auto it = st.relayedMsgs.find({ item->history()->peer->id.value, item->id.bare });
				it != st.relayedMsgs.end()) {
			senderUid = it->second;
		}
	}
	if (!senderUid && item->from() && peerIsUser(item->from()->id)) {
		senderUid = peerToUser(item->from()->id).bare;
	}
	if (!senderUid) {
		return std::nullopt;
	}
	const auto altSession = getSession(static_cast<ID>(senderUid));
	if (!altSession) {
		return std::nullopt;
	}
	const auto altHistory = altSession->data().historyLoaded(item->history()->peer->id);
	if (!altHistory) {
		return std::nullopt;
	}
	return item->id > altHistory->outboxReadTillId();
}

void NotifyAltOutboxRead(not_null<History*> altHistory) {
	if (!altHistory->peer->isChannel()) {
		return;
	}
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return;
	}
	const auto altUid = altHistory->session().userId().bare;
	const auto peerId = altHistory->peer->id;
	for (const auto &[index, account] : Core::App().domain().accounts()) {
		if (const auto session = account->maybeSession()) {
			if (session->userId().bare == altUid) {
				continue;
			}
			if (const auto viewerHistory = session->data().historyLoaded(peerId)) {
				session->changes().historyUpdated(
					viewerHistory,
					Data::HistoryUpdate::Flag::OutboxRead);
			}
		}
	}
}

bool TryRelayReadParticipants(
		not_null<HistoryItem*> item,
		Fn<void(const MTPVector<MTPReadParticipantDate> &)> done,
		Fn<void()> fail) {
	if (!IsRelayed(item)) {
		return false;
	}
	const auto channel = item->history()->peer->asChannel();
	if (!channel) {
		return false;
	}
	uint64 senderUid = 0;
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		if (const auto it = st.relayedMsgs.find({ item->history()->peer->id.value, item->id.bare });
				it != st.relayedMsgs.end()) {
			senderUid = it->second;
		}
	}
	if (!senderUid && item->from() && peerIsUser(item->from()->id)) {
		senderUid = peerToUser(item->from()->id).bare;
	}
	if (!senderUid) {
		return false;
	}
	const auto msgId = item->id;
	return WithAltChannel(
		channel,
		item->topicRootId(),
		u"read-participants #%1"_q.arg(msgId.bare),
		[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
			altSession->api().request(MTPmessages_GetMessageReadParticipants(
				altChannel->input(),
				MTP_int(msgId.bare)
			)).done([=](const MTPVector<MTPReadParticipantDate> &result) {
				if (done) {
					done(result);
				}
			}).fail([=] {
				if (fail) {
					fail();
				}
			}).send();
		},
		[=](const QString &) {
			if (fail) {
				fail();
			}
		},
		senderUid);
}

bool ShouldSuppressTyping(not_null<History*> history, MsgId topMsgId) {
	return ShouldBypassJoinToSend(history->peer->asChannel(), topMsgId);
}

bool ApplyAltReactions(
		not_null<HistoryItem*> item,
		std::vector<Data::MessageReaction> &list,
		base::flat_map<Data::ReactionId, std::vector<Data::RecentReaction>> &recent) {
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return false;
	}
	const auto channel = item->history()->peer->asChannel();
	if (!IsSupportedChannel(channel, cfg)) {
		return false;
	}
	const auto viewerUid = item->history()->session().userId().bare;
	const auto activeUid = ResolveActiveSenderUserId(channel, item->topicRootId(), cfg);
	if (!activeUid || activeUid == viewerUid) {
		return false;
	}
	const auto key = std::make_pair(peerToChannel(channel->id).bare, item->id.bare);
	const auto nowMs = QDateTime::currentMSecsSinceEpoch();
	bool inPendingWindow = false;
	std::vector<Data::ReactionId> stored;
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		if (const auto pit = st.pendingReactionUntilMs.find(key); pit != st.pendingReactionUntilMs.end()) {
			if (nowMs < pit->second) {
				inPendingWindow = true;
			} else {
				st.pendingReactionUntilMs.erase(pit);
			}
		}
		if (const auto it = st.altReactions.find(key); it != st.altReactions.end()) {
			stored = it->second;
		}
	}

	bool modified = false;
	const auto altPeerId = peerFromUser(UserId(activeUid));
	if (!inPendingWindow) {
		for (auto &[rid, rlist] : recent) {
			for (auto &rec : rlist) {
				if (rec.peer->id == altPeerId) {
					if (!rec.my) {
						rec.my = true;
						modified = true;
					}
					if (std::find(stored.begin(), stored.end(), rid) == stored.end()) {
						stored.push_back(rid);
					}
				}
			}
		}
	}
	if (stored.empty()) {
		return modified;
	}
	for (auto &entry : list) {
		if (entry.count <= 0) {
			continue;
		}
		if (std::find(stored.begin(), stored.end(), entry.id) != stored.end()) {
			if (!entry.my) {
				entry.my = true;
				modified = true;
			}
		}
	}
	return modified;
}

PeerData *ResolveReactionPeer(not_null<HistoryItem*> item) {
	const auto channel = item->history()->peer->asChannel();
	const auto cfg = GetConfig();
	const auto activeUid = ResolveActiveSenderUserId(channel, item->topicRootId(), cfg);
	if (!activeUid || activeUid == item->history()->session().userId().bare) {
		return nullptr;
	}
	auto targetId = peerFromUser(UserId(activeUid));
	if (const auto altSession = getSession(static_cast<ID>(activeUid))) {
		if (const auto altChannel = altSession->data().channelLoaded(peerToChannel(channel->id));
				altChannel && CheckAltChannel(altChannel, false) == AltChatState::Ok) {
			targetId = altSession->sendAsPeers().resolveChosen(altChannel)->id;
		}
	}
	return item->history()->owner().peer(targetId);
}

bool TryRelayReaction(not_null<HistoryItem*> item, bool addToRecent) {
	const auto channel = item->history()->peer->asChannel();
	const auto topicRootId = item->topicRootId();
	if (!ShouldBypassJoinToSend(channel, topicRootId)) {
		return false;
	}
	const auto msgId = item->id;
	const auto chosen = item->chosenReactions();
	{
		std::vector<Data::ReactionId> stored;
		for (const auto &r : chosen) {
			if (!r.paid()) {
				stored.push_back(r);
			}
		}
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		const auto key = std::make_pair(peerToChannel(channel->id).bare, msgId.bare);
		st.pendingReactionUntilMs[key] = QDateTime::currentMSecsSinceEpoch() + 5000;
		if (stored.empty()) {
			st.altReactions.erase(key);
		} else {
			st.altReactions[key] = std::move(stored);
		}
	}
	return WithAltChannel(
		channel,
		topicRootId,
		u"reaction"_q,
		[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
			SendReactionViaAlt(altSession, altChannel, msgId, chosen, addToRecent);
		});
}

bool TryRelayBotCallback(
		not_null<HistoryItem*> item,
		const QByteArray &data,
		Fn<void(const MTPmessages_BotCallbackAnswer &)> done,
		Fn<void(const MTP::Error &)> fail) {
	const auto channel = item->history()->peer->asChannel();
	const auto topicRootId = item->topicRootId();
	if (!ShouldBypassJoinToSend(channel, topicRootId)) {
		return false;
	}
	const auto msgId = item->id;
	return WithAltChannel(
		channel,
		topicRootId,
		u"bot-callback #%1"_q.arg(msgId.bare),
		[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
			using Flag = MTPmessages_GetBotCallbackAnswer::Flag;
			const auto flags = data.isEmpty() ? Flag(0) : Flag::f_data;
			altSession->api().request(MTPmessages_GetBotCallbackAnswer(
				MTP_flags(flags),
				altChannel->input(),
				MTP_int(msgId.bare),
				MTP_bytes(data),
				MTP_inputCheckPasswordEmpty()
			)).done([=](const MTPmessages_BotCallbackAnswer &result) {
				if (done) {
					done(result);
				}
			}).fail([=](const MTP::Error &error) {
				if (fail) {
					fail(error);
				}
			}).send();
		},
		[=](const QString &err) {
			if (fail) {
				fail(MTP::Error::Local(err, err));
			}
		});
}

bool TryRelayMessage(Api::MessageToSend &message) {
	const auto history = message.action.history;
	const auto mainChannel = history->peer->asChannel();
	const auto topicRootId = message.action.replyTo.topicRootId;
	if (!ShouldBypassJoinToSend(mainChannel, topicRootId)) {
		return false;
	}
	if (message.action.options.scheduled) {
		Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrScheduledUnsupported(tr::now));
		return true;
	}
	if (message.action.options.price || message.action.options.starsApproved) {
		Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrPaidUnsupported(tr::now));
		return true;
	}

	const auto cleanedText = StripMentionNameTags(message.textWithTags);
	const auto origReplyTo = message.action.replyTo;
	const auto origOptions = message.action.options;
	const auto webPage = message.webPage;

	if (message.action.clearDraft) {
		history->clearCloudDraft(
			origReplyTo.topicRootId,
			origReplyTo.monoforumPeerId);
	}

	return WithAltChannel(
		mainChannel,
		topicRootId,
		u"send text"_q,
		[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
			SendViaAlt(altSession, altChannel, cleanedText, origReplyTo, origOptions, webPage);
		});
}

bool TryRelaySendFiles(
		Ui::PreparedList &&list,
		SendMediaType type,
		std::shared_ptr<SendingAlbum> album,
		const Api::SendAction &action) {
	const auto history = action.history;
	const auto mainChannel = history->peer->asChannel();
	const auto topicRootId = action.replyTo.topicRootId;
	if (!ShouldBypassJoinToSend(mainChannel, topicRootId)) {
		return false;
	}
	if (action.options.scheduled) {
		Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrScheduledUnsupported(tr::now));
		return true;
	}
	if (action.options.price || action.options.starsApproved) {
		Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrPaidUnsupported(tr::now));
		return true;
	}
	if (action.clearDraft) {
		history->clearCloudDraft(topicRootId, action.replyTo.monoforumPeerId);
	}
	for (auto &file : list.files) {
		file.caption = StripMentionNameTags(file.caption);
	}
	const auto sharedList = std::make_shared<Ui::PreparedList>(std::move(list));
	const auto hasAlbum = (album != nullptr);
	const auto origReplyTo = action.replyTo;
	const auto origOptions = action.options;
	return WithAltChannel(
		mainChannel,
		topicRootId,
		u"send media"_q,
		[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
			const auto altAction = MakeAltAction(altSession, altChannel, origReplyTo, origOptions);
			auto altAlbum = hasAlbum ? std::make_shared<SendingAlbum>() : nullptr;
			altSession->api().sendFiles(
				std::move(*sharedList),
				type,
				std::move(altAlbum),
				altAction);
		});
}

bool TryRelaySendVoice(
		QByteArray result,
		VoiceWaveform waveform,
		crl::time duration,
		bool video,
		Api::RoundVideoSource videoSource,
		rpl::producer<HistoryTranscription> transcription,
		const Api::SendAction &action) {
	const auto history = action.history;
	const auto mainChannel = history->peer->asChannel();
	const auto topicRootId = action.replyTo.topicRootId;
	if (!ShouldBypassJoinToSend(mainChannel, topicRootId)) {
		return false;
	}
	if (action.options.scheduled) {
		Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrScheduledUnsupported(tr::now));
		return true;
	}
	if (action.options.price || action.options.starsApproved) {
		Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrPaidUnsupported(tr::now));
		return true;
	}
	const auto origReplyTo = action.replyTo;
	const auto origOptions = action.options;
	return WithAltChannel(
		mainChannel,
		topicRootId,
		u"send voice"_q,
		[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
			const auto altAction = MakeAltAction(altSession, altChannel, origReplyTo, origOptions);
			altSession->api().sendVoiceMessage(
				result,
				waveform,
				duration,
				video,
				videoSource,
				rpl::duplicate(transcription),
				altAction);
		});
}

bool TryRelayExistingDocument(
		Api::MessageToSend &message,
		not_null<DocumentData*> document) {
	const auto history = message.action.history;
	const auto mainChannel = history->peer->asChannel();
	const auto topicRootId = message.action.replyTo.topicRootId;
	if (!ShouldBypassJoinToSend(mainChannel, topicRootId)) {
		return false;
	}
	if (message.action.options.scheduled) {
		Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrScheduledUnsupported(tr::now));
		return true;
	}
	if (message.action.options.price || message.action.options.starsApproved) {
		Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrPaidUnsupported(tr::now));
		return true;
	}
	const auto origReplyTo = message.action.replyTo;
	const auto origOptions = message.action.options;
	const auto cleanedText = StripMentionNameTags(message.textWithTags);
	const auto viewerUserId = history->session().userId().bare;
	const auto docId = document->id;
	const auto sticker = document->sticker();
	auto stickerSet = sticker ? sticker->set : StickerSetIdentifier();
	if (sticker && stickerSet.shortName.isEmpty() && stickerSet.id) {
		const auto &sets = document->owner().stickers().sets();
		if (const auto it = sets.find(stickerSet.id); it != sets.end()) {
			if (!it->second->shortName.isEmpty()) {
				stickerSet.shortName = it->second->shortName;
			}
		}
	}
	const auto filepath = document->filepath(true);
	const auto activeView = document->activeMediaView();
	const auto mediaView = activeView ? activeView : document->createMediaView();
	const auto rawBytes = mediaView ? mediaView->bytes() : QByteArray();
	const auto isAnimation = document->isAnimation();
	const auto filename = document->filename();

	return WithAltChannel(
		mainChannel,
		topicRootId,
		sticker ? u"send sticker"_q : u"send doc/gif"_q,
		[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
			const auto altUserId = altSession->userId().bare;
			const auto discId = peerToChannel(altChannel->id);
			const auto sendPreparedFile = [=](const QString &path) {
				const auto liveAlt = getSession(static_cast<ID>(altUserId));
				const auto liveCh = liveAlt
					? liveAlt->data().channelLoaded(discId)
					: nullptr;
				if (!liveAlt || !liveCh) {
					return;
				}
				auto list = Storage::PrepareMediaList(
					QStringList{ path },
					st::sendMediaPreviewSize,
					false);
				if (list.files.empty()) {
					Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrMediaPrepareFailed(tr::now));
					return;
				}
				list.files.front().caption = cleanedText;
				const auto altAction = MakeAltAction(liveAlt, liveCh, origReplyTo, origOptions);
				liveAlt->api().sendFiles(
					std::move(list),
					isAnimation ? SendMediaType::Photo : SendMediaType::File,
					nullptr,
					altAction);
			};

			const auto sendViaTempOrDownload = [=] {
				if (!filepath.isEmpty() && QFileInfo::exists(filepath)) {
					sendPreparedFile(filepath);
					return;
				}
				const auto ext = !QFileInfo(filename).suffix().isEmpty()
					? (u"."_q + QFileInfo(filename).suffix())
					: (isAnimation ? u".mp4"_q : (sticker ? u".webp"_q : u".bin"_q));
				if (!rawBytes.isEmpty()) {
					auto tmp = QTemporaryFile(QDir::tempPath() + u"/ayu_relay_XXXXXX"_q + ext);
					tmp.setAutoRemove(false);
					if (tmp.open()) {
						tmp.write(rawBytes);
						const auto tmpPath = tmp.fileName();
						tmp.close();
						sendPreparedFile(tmpPath);
						return;
					}
				}
				const auto liveViewer = getSession(static_cast<ID>(viewerUserId));
				const auto liveDoc = liveViewer
					? liveViewer->data().document(docId).get()
					: nullptr;
				if (!liveViewer || !liveDoc) {
					Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrMediaUnavailable(tr::now));
					return;
				}
				if (const auto livePath = liveDoc->filepath(true);
						!livePath.isEmpty() && QFileInfo::exists(livePath)) {
					sendPreparedFile(livePath);
					return;
				}
				auto tmp = QTemporaryFile(QDir::tempPath() + u"/ayu_relay_dl_XXXXXX"_q + ext);
				tmp.setAutoRemove(false);
				if (!tmp.open()) {
					Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrTempFileFailed(tr::now));
					return;
				}
				const auto tmpPath = tmp.fileName();
				tmp.close();
				const auto lifetime = std::make_shared<rpl::lifetime>();
				liveViewer->downloaderTaskFinished(
				) | rpl::on_next([=] {
					const auto docNow = getSession(static_cast<ID>(viewerUserId))
						? getSession(static_cast<ID>(viewerUserId))->data().document(docId).get()
						: nullptr;
					if (!docNow || !docNow->loading()) {
						lifetime->destroy();
						if (QFileInfo::exists(tmpPath) && QFileInfo(tmpPath).size() > 0) {
							sendPreparedFile(tmpPath);
						} else {
							Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrMediaDownloadFailed(tr::now));
						}
					}
				}, *lifetime);
				liveDoc->save(Data::FileOrigin(), tmpPath);
			};

			const auto fetchStickerOnAlt = [=](const MTPInputStickerSet &inputSet) {
				const auto liveAlt = getSession(static_cast<ID>(altUserId));
				const auto liveCh = liveAlt
					? liveAlt->data().channelLoaded(discId)
					: nullptr;
				if (!liveAlt || !liveCh) {
					return;
				}
				liveAlt->api().request(MTPmessages_GetStickerSet(
					inputSet,
					MTP_int(0)
				)).done([=](const MTPmessages_StickerSet &result) {
					const auto curAlt = getSession(static_cast<ID>(altUserId));
					const auto curCh = curAlt
						? curAlt->data().channelLoaded(discId)
						: nullptr;
					if (!curAlt || !curCh) {
						return;
					}
					DocumentData *altDoc = nullptr;
					result.match([&](const MTPDmessages_stickerSet &data) {
						for (const auto &doc : data.vdocuments().v) {
							const auto parsed = curAlt->data().processDocument(doc);
							if (parsed->id == docId) {
								altDoc = parsed;
								break;
							}
						}
					}, [](const MTPDmessages_stickerSetNotModified &) {
					});
					if (!altDoc) {
						sendViaTempOrDownload();
						return;
					}
					Api::MessageToSend altMsg(
						MakeAltAction(curAlt, curCh, origReplyTo, origOptions));
					altMsg.textWithTags = cleanedText;
					Api::SendExistingDocument(std::move(altMsg), altDoc);
				}).fail([=](const MTP::Error &) {
					sendViaTempOrDownload();
				}).send();
			};

			if (sticker && !stickerSet.shortName.isEmpty()) {
				fetchStickerOnAlt(MTP_inputStickerSetShortName(MTP_string(stickerSet.shortName)));
				return;
			}
			if (sticker && stickerSet.id) {
				if (const auto liveViewer = getSession(static_cast<ID>(viewerUserId))) {
					liveViewer->api().request(MTPmessages_GetStickerSet(
						MTP_inputStickerSetID(
							MTP_long(stickerSet.id),
							MTP_long(stickerSet.accessHash)),
						MTP_int(0)
					)).done([=](const MTPmessages_StickerSet &res) {
						QString shortName;
						res.match([&](const MTPDmessages_stickerSet &data) {
							shortName = qs(data.vset().data().vshort_name());
						}, [](const MTPDmessages_stickerSetNotModified &) {
						});
						if (!shortName.isEmpty()) {
							fetchStickerOnAlt(MTP_inputStickerSetShortName(MTP_string(shortName)));
						} else {
							fetchStickerOnAlt(MTP_inputStickerSetID(
								MTP_long(stickerSet.id),
								MTP_long(stickerSet.accessHash)));
						}
					}).fail([=](const MTP::Error &) {
						sendViaTempOrDownload();
					}).send();
					return;
				}
			}

			sendViaTempOrDownload();
		});
}

bool TryRelayExistingPhoto(
		Api::MessageToSend &message,
		not_null<PhotoData*> photo) {
	const auto history = message.action.history;
	const auto mainChannel = history->peer->asChannel();
	const auto topicRootId = message.action.replyTo.topicRootId;
	if (!ShouldBypassJoinToSend(mainChannel, topicRootId)) {
		return false;
	}
	const auto origReplyTo = message.action.replyTo;
	const auto origOptions = message.action.options;
	const auto cleanedText = StripMentionNameTags(message.textWithTags);
	const auto view = photo->createMediaView();
	const auto image = view ? view->image(Data::PhotoSize::Large) : nullptr;
	const auto qimg = image ? image->original() : QImage();
	if (qimg.isNull()) {
		Ui::Toast::Show(u"Account Relay: "_q + tr::ayu_CommentRelayErrPhotoNotLoaded(tr::now));
		return true;
	}
	return WithAltChannel(
		mainChannel,
		topicRootId,
		u"send photo"_q,
		[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
			auto list = Storage::PrepareMediaFromImage(
				QImage(qimg),
				QByteArray(),
				st::sendMediaPreviewSize);
			if (list.files.empty()) {
				return;
			}
			list.files.front().caption = cleanedText;
			const auto altAction = MakeAltAction(altSession, altChannel, origReplyTo, origOptions);
			altSession->api().sendFiles(
				std::move(list),
				SendMediaType::Photo,
				nullptr,
				altAction);
		});
}

bool TryRelayEditMessage(
		not_null<HistoryItem*> item,
		const TextWithEntities &text,
		const Data::WebPageDraft &webpage,
		Api::SendOptions options,
		Fn<void(mtpRequestId)> done,
		Fn<void(const QString &, mtpRequestId)> fail) {
	if (!IsRelayed(item)) {
		return false;
	}
	const auto history = item->history();
	const auto mainChannel = history->peer->asChannel();
	if (!mainChannel) {
		return false;
	}
	const auto mainUserId = history->session().userId().bare;
	const auto discId = peerToChannel(mainChannel->id);
	const auto msgId = item->id;
	const auto topicRootId = item->topicRootId();
	const auto hasMedia = (item->media() != nullptr);
	uint64 senderUid = 0;
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		if (const auto it = st.relayedMsgs.find({ history->peer->id.value, msgId.bare });
				it != st.relayedMsgs.end()) {
			senderUid = it->second;
		}
	}
	if (!senderUid && item->from() && peerIsUser(item->from()->id)) {
		senderUid = peerToUser(item->from()->id).bare;
	}
	return WithAltChannel(
		mainChannel,
		topicRootId,
		u"edit #%1"_q.arg(msgId.bare),
		[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
			using Flag = MTPmessages_EditMessage::Flag;
			const auto sentEntities = Api::EntitiesToMTP(
				altSession,
				text.entities,
				Api::ConvertOption::SkipLocal);
			auto flags = MTPmessages_EditMessage::Flags(0);
			if (!text.text.isEmpty() || hasMedia) {
				flags |= Flag::f_message;
			}
			if (!sentEntities.v.empty()) {
				flags |= Flag::f_entities;
			}
			if (webpage.removed) {
				flags |= Flag::f_no_webpage;
			}
			if (webpage.invert) {
				flags |= Flag::f_invert_media;
			}
			altSession->api().request(MTPmessages_EditMessage(
				MTP_flags(flags),
				altChannel->input(),
				MTP_int(msgId.bare),
				MTP_string(text.text),
				MTPVector<MTPTranscriptionTimestamp>(),
				Data::WebPageForMTP(webpage, text.text.isEmpty()),
				MTPReplyMarkup(),
				sentEntities,
				MTP_int(0),
				MTP_int(0),
				MTP_int(0),
				MTPInputRichMessage()
			)).done([=](const MTPUpdates &result, mtpRequestId requestId) {
				altSession->api().applyUpdates(result);
				if (const auto liveMain = getSession(static_cast<ID>(mainUserId))) {
					if (const auto liveCh = liveMain->data().channelLoaded(discId)) {
						liveMain->api().request(MTPchannels_GetMessages(
							liveCh->inputChannel(),
							MTP_vector<MTPInputMessage>(1, MTP_inputMessageID(MTP_int(msgId.bare)))
						)).done([=](const MTPmessages_Messages &res) {
							res.match([&](const MTPDmessages_channelMessages &d) {
								liveMain->data().processUsers(d.vusers());
								liveMain->data().processChats(d.vchats());
								liveMain->data().processMessages(d.vmessages(), NewMessageType::Existing);
							}, [&](const MTPDmessages_messages &d) {
								liveMain->data().processUsers(d.vusers());
								liveMain->data().processChats(d.vchats());
								liveMain->data().processMessages(d.vmessages(), NewMessageType::Existing);
							}, [&](const MTPDmessages_messagesSlice &d) {
								liveMain->data().processUsers(d.vusers());
								liveMain->data().processChats(d.vchats());
								liveMain->data().processMessages(d.vmessages(), NewMessageType::Existing);
							}, [](const MTPDmessages_messagesNotModified &) {
							});
						}).send();
					}
				}
				if (done) {
					done(0);
				}
			}).fail([=](const MTP::Error &err, mtpRequestId) {
				Ui::Toast::Show(
					u"Account Relay: "_q
					+ tr::ayu_CommentRelayErrEditFailed(tr::now, lt_code, err.type()));
				if (fail) {
					fail(err.type(), 0);
				}
			}).send();
		},
		[=](const QString &err) {
			if (fail) {
				fail(err, 0);
			}
		},
		senderUid);
}

bool TryRelayDeleteMessages(
		not_null<History*> history,
		const QVector<MTPint> &ids,
		QVector<MTPint> &remainingIds) {
	const auto mainChannel = history->peer->asChannel();
	if (!mainChannel || !IsActive()) {
		return false;
	}
	const auto cfg = GetConfig();
	const auto mainUserId = history->session().userId().bare;
	std::map<uint64, QVector<MTPint>> bySender;
	remainingIds.clear();
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		for (const auto &id : ids) {
			uint64 senderUid = 0;
			if (const auto it = st.relayedMsgs.find({ history->peer->id.value, id.v });
					it != st.relayedMsgs.end()) {
				senderUid = it->second;
			} else if (const auto item = history->owner().message(history->peer->id, MsgId(id.v))) {
				if (item->from() && peerIsUser(item->from()->id)) {
					senderUid = peerToUser(item->from()->id).bare;
				}
			}
			if (IsEligibleOtherUser(cfg, mainUserId, senderUid)) {
				bySender[senderUid].push_back(id);
			} else {
				remainingIds.push_back(id);
			}
		}
	}
	if (bySender.empty()) {
		return false;
	}
	const auto discId = peerToChannel(mainChannel->id);
	for (const auto &[senderUid, relayedIds] : bySender) {
		WithAltChannel(
			mainChannel,
			MsgId(0),
			u"delete %1"_q.arg(relayedIds.size()),
			[=](not_null<Main::Session*> altSession, not_null<ChannelData*> altChannel) {
				altSession->api().request(MTPchannels_DeleteMessages(
					altChannel->inputChannel(),
					MTP_vector<MTPint>(relayedIds)
				)).done([=](const MTPmessages_AffectedMessages &result) {
					altSession->api().applyAffectedMessages(altChannel, result);
					if (const auto liveMain = getSession(static_cast<ID>(mainUserId))) {
						if (const auto liveCh = liveMain->data().channelLoaded(discId)) {
							for (const auto &id : relayedIds) {
								if (const auto item = liveMain->data().message(liveCh->id, MsgId(id.v))) {
									item->destroy();
								}
							}
						}
					}
				}).fail([=](const MTP::Error &err) {
					Ui::Toast::Show(
						u"Account Relay: "_q
						+ tr::ayu_CommentRelayErrDeleteFailed(tr::now, lt_code, err.type()));
				}).send();
			},
			nullptr,
			senderUid);
	}
	return true;
}

namespace {

constexpr auto kRepliesFetchCooldownMs = qint64(15'000);
constexpr auto kRepliesFetchLimit = 50;

[[nodiscard]] PeerId RepliesPeerIdFor(not_null<Main::Session*> session) {
	constexpr auto kProductionId = peerFromUser(1271266957);
	constexpr auto kTestId = peerFromUser(708513);
	return session->mtp().isTestMode() ? kTestId : kProductionId;
}

[[nodiscard]] ChannelData *FindJoinedDiscussionInList(
		not_null<Dialogs::MainList*> list,
		PeerId savedPeerId) {
	for (const auto &row : list->indexed()->all()) {
		if (const auto history = row->history()) {
			if (const auto ch = history->peer->asChannel()) {
				if (ch->isBroadcast() && ch->amIn()) {
					if (const auto linked = ch->discussionLink();
						linked && linked->id == savedPeerId) {
						return linked;
					}
				}
			}
		}
	}
	return nullptr;
}

[[nodiscard]] ChannelData *ResolveTargetDiscussionPeer(
		not_null<Main::Session*> targetSession,
		not_null<Main::Session*> altSession,
		PeerId savedPeerId,
		int *fullPeerBudget) {
	const auto canRequestFull = [&] {
		if (!fullPeerBudget || *fullPeerBudget <= 0) {
			return false;
		}
		--(*fullPeerBudget);
		return true;
	};
	if (!peerIsChannel(savedPeerId)) {
		return nullptr;
	}
	const auto savedChanId = peerToChannel(savedPeerId);
	const auto curChan = targetSession->data().channelLoaded(savedChanId);
	if (curChan) {
		if (curChan->amIn()) {
			return curChan;
		}
		if (const auto linked = curChan->discussionLink();
			linked && linked->amIn()) {
			return curChan;
		}
	}
	if (const auto altChan = altSession->data().channelLoaded(savedChanId)) {
		if (const auto altLinked = altChan->discussionLink()) {
			if (const auto curLinked = targetSession->data().channelLoaded(
					peerToChannel(altLinked->id));
				curLinked && curLinked->amIn()) {
				if (curChan) {
					return curChan;
				}
				if (const auto curDisc = curLinked->discussionLink()) {
					return curDisc;
				}
				if (canRequestFull()) {
					targetSession->api().requestFullPeer(curLinked);
				}
				return nullptr;
			}
		} else if (!altChan->discussionLinkKnown() && canRequestFull()) {
			altSession->api().requestFullPeer(altChan);
		}
	}
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		if (const auto it = st.origins.find(savedChanId.bare);
			it != st.origins.end() && it->second.origChannel) {
			if (const auto origChan = targetSession->data().channelLoaded(
					it->second.origChannel);
				origChan && origChan->amIn()) {
				if (curChan) {
					return curChan;
				}
				if (const auto curDisc = origChan->discussionLink()) {
					return curDisc;
				}
				if (canRequestFull()) {
					targetSession->api().requestFullPeer(origChan);
				}
				return nullptr;
			}
		}
	}
	if (const auto found = FindJoinedDiscussionInList(
			targetSession->data().chatsList(),
			savedPeerId)) {
		return found;
	}
	if (const auto archive = targetSession->data().folderLoaded(Data::Folder::kId)) {
		if (const auto found = FindJoinedDiscussionInList(
				targetSession->data().chatsList(archive),
				savedPeerId)) {
			return found;
		}
	}
	return nullptr;
}

[[nodiscard]] bool HasNativeReplyInHistory(
		not_null<History*> history,
		PeerId savedPeerId,
		MsgId savedMsgId) {
	for (const auto &block : history->blocks) {
		for (const auto &view : block->messages) {
			const auto item = view->data();
			if (item->isLocal()) {
				continue;
			}
			if (const auto fwd = item->Get<HistoryMessageForwarded>()) {
				if (fwd->savedFromPeer
					&& fwd->savedFromPeer->id == savedPeerId
					&& fwd->savedFromMsgId == savedMsgId) {
					return true;
				}
			}
		}
	}
	return false;
}

[[nodiscard]] MTPMessageReplyHeader BuildTargetReplyHeader(
		not_null<ChannelData*> targetSavedPeer,
		const MTPMessageReplyHeader *src) {
	if (!src || src->type() != mtpc_messageReplyHeader) {
		return MTPMessageReplyHeader();
	}
	const auto &d = src->c_messageReplyHeader();
	const auto msgId = d.vreply_to_msg_id();
	if (!msgId) {
		return MTPMessageReplyHeader();
	}
	using RFlag = MTPDmessageReplyHeader::Flag;
	auto flags = RFlag::f_reply_to_msg_id | RFlag::f_reply_to_peer_id;
	if (d.is_forum_topic()) {
		flags |= RFlag::f_forum_topic;
	}
	if (d.is_quote()) {
		flags |= RFlag::f_quote;
	}
	const auto topId = d.vreply_to_top_id();
	if (topId) {
		flags |= RFlag::f_reply_to_top_id;
	}
	const auto quoteText = d.vquote_text();
	if (quoteText) {
		flags |= RFlag::f_quote_text;
	}
	const auto quoteEntities = d.vquote_entities();
	if (quoteEntities) {
		flags |= RFlag::f_quote_entities;
	}
	const auto quoteOffset = d.vquote_offset();
	if (quoteOffset) {
		flags |= RFlag::f_quote_offset;
	}
	return MTP_messageReplyHeader(
		MTP_flags(flags),
		*msgId,
		peerToMTP(targetSavedPeer->id),
		MTPMessageFwdHeader(),
		MTPMessageMedia(),
		topId ? *topId : MTPint(),
		quoteText ? *quoteText : MTPstring(),
		quoteEntities ? *quoteEntities : MTPVector<MTPMessageEntity>(),
		quoteOffset ? *quoteOffset : MTPint(),
		MTPint(),
		MTPbytes(),
		MTPVector<MTPRichText>());
}

[[nodiscard]] MTPMessageReplyHeader BuildTargetReplyHeaderFromItem(
		not_null<Main::Session*> targetSession,
		not_null<ChannelData*> targetSavedPeer,
		not_null<HistoryItem*> item) {
	const auto reply = item->Get<HistoryMessageReply>();
	if (!reply || !reply->fields().messageId) {
		return MTPMessageReplyHeader();
	}
	const auto &f = reply->fields();
	using RFlag = MTPDmessageReplyHeader::Flag;
	auto flags = RFlag::f_reply_to_msg_id | RFlag::f_reply_to_peer_id;
	if (f.topicPost) {
		flags |= RFlag::f_forum_topic;
	}
	if (f.manualQuote) {
		flags |= RFlag::f_quote;
	}
	const auto hasQuoteText = !f.quote.text.isEmpty();
	if (hasQuoteText) {
		flags |= RFlag::f_quote_text;
	}
	const auto quoteEntities = hasQuoteText
		? Api::EntitiesToMTP(
			targetSession,
			f.quote.entities,
			Api::ConvertOption::SkipLocal)
		: MTPVector<MTPMessageEntity>();
	if (!quoteEntities.v.isEmpty()) {
		flags |= RFlag::f_quote_entities;
	}
	if (f.quoteOffset > 0) {
		flags |= RFlag::f_quote_offset;
	}
	return MTP_messageReplyHeader(
		MTP_flags(flags),
		MTP_int(f.messageId.bare),
		peerToMTP(targetSavedPeer->id),
		MTPMessageFwdHeader(),
		MTPMessageMedia(),
		MTPint(),
		hasQuoteText ? MTP_string(f.quote.text) : MTPstring(),
		quoteEntities,
		(f.quoteOffset > 0) ? MTP_int(f.quoteOffset) : MTPint(),
		MTPint(),
		MTPbytes(),
		MTPVector<MTPRichText>());
}

void InjectAggregatedReply(
		not_null<History*> targetHistory,
		not_null<Main::Session*> altSession,
		not_null<ChannelData*> targetSavedPeer,
		MsgId savedMsgId,
		TimeId date,
		PeerId fromPeerId,
		const QString &senderName,
		const QString &text,
		const MTPVector<MTPMessageEntity> &entities,
		bool hasEntities,
		const MTPMessageReplyHeader &replyHeader) {
	if (!targetHistory->loadedAtBottom() || !savedMsgId) {
		return;
	}
	const auto targetUid = targetHistory->session().userId().bare;
	const auto dedupKey = std::make_pair(targetSavedPeer->id.value, savedMsgId.bare);
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		if (st.aggregatedReplyKeys[targetUid].contains(dedupKey)) {
			return;
		}
	}
	if (HasNativeReplyInHistory(targetHistory, targetSavedPeer->id, savedMsgId)) {
		return;
	}

	const auto altName = altSession->user()->name();
	const auto displayFrom = senderName.isEmpty() ? altName : senderName;
	const auto loadedFrom = fromPeerId
		? targetHistory->owner().peerLoaded(fromPeerId)
		: nullptr;
	const auto body = text.isEmpty() ? u"[Media]"_q : text;
	const auto localId = targetHistory->owner().nextLocalMessageId();
	const auto hasReply = (replyHeader.type() == mtpc_messageReplyHeader);

	using Flag = MTPDmessage::Flag;
	const auto flags = Flag::f_from_id
		| Flag::f_fwd_from
		| (hasReply ? Flag::f_reply_to : Flag(0))
		| (hasEntities ? Flag::f_entities : Flag(0));
	using FwdFlag = MTPDmessageFwdHeader::Flag;
	// WHY: omitting f_saved_from_name/f_saved_from_id lets @replies render
	// the message natively with author + group + reply bar instead of
	// "Forwarded from".
	const auto fwdFlags = (loadedFrom ? FwdFlag::f_from_id : FwdFlag::f_from_name)
		| FwdFlag::f_saved_from_peer
		| FwdFlag::f_saved_from_msg_id;

	const auto mtpMsg = MTP_message(
		MTP_flags(flags),
		MTP_int(localId.bare),
		peerToMTP(targetHistory->peer->id),
		MTPint(),
		MTPstring(),
		peerToMTP(targetHistory->peer->id),
		MTPPeer(),
		MTP_messageFwdHeader(
			MTP_flags(fwdFlags),
			loadedFrom ? peerToMTP(loadedFrom->id) : MTPPeer(),
			loadedFrom ? MTPstring() : MTP_string(displayFrom),
			MTP_int(date),
			MTPint(),
			MTPstring(),
			peerToMTP(targetSavedPeer->id),
			MTP_int(savedMsgId.bare),
			MTPPeer(),
			MTPstring(),
			MTPint(),
			MTPstring()),
		MTPlong(),
		MTPlong(),
		MTPPeer(),
		replyHeader,
		MTP_int(date),
		MTP_string(body),
		MTPVector<MTPTranscriptionTimestamp>(),
		MTPMessageMedia(),
		MTPReplyMarkup(),
		entities,
		MTPint(),
		MTPint(),
		MTPMessageReplies(),
		MTPint(),
		MTPstring(),
		MTPlong(),
		MTPMessageReactions(),
		MTPVector<MTPRestrictionReason>(),
		MTPint(),
		MTPint(),
		MTPlong(),
		MTPFactCheck(),
		MTPint(),
		MTPlong(),
		MTPSuggestedPost(),
		MTPint(),
		MTPstring(),
		MTPRichMessage());

	targetHistory->addNewMessage(
		localId,
		mtpMsg,
		MessageFlag::Local,
		NewMessageType::Unread);

	auto &st = GetState();
	std::lock_guard<std::mutex> lock(st.mutex);
	st.aggregatedReplyLocalIds[targetUid].push_back(localId);
	st.aggregatedReplyKeys[targetUid].insert(dedupKey);
}

void SyncAggregatedReplies(not_null<History*> targetHistory, bool force) {
	const auto cfg = GetConfig();
	if (!cfg.enabled || !cfg.aggregateReplies) {
		return;
	}
	if (!targetHistory->peer->isRepliesChat() || !targetHistory->loadedAtBottom()) {
		return;
	}
	const auto targetSession = &targetHistory->session();
	const auto targetUid = targetSession->userId().bare;
	const auto nowMs = QDateTime::currentMSecsSinceEpoch();

	for (const auto &[index, account] : Core::App().domain().accounts()) {
		const auto altSession = account->maybeSession();
		if (!altSession
			|| altSession == targetSession
			|| altSession->mtp().dcstate() != MTP::ConnectedState) {
			continue;
		}
		const auto altUid = altSession->userId().bare;
		{
			auto &st = GetState();
			std::lock_guard<std::mutex> lock(st.mutex);
			const auto pairKey = std::make_pair(targetUid, altUid);
			if (!force) {
				const auto it = st.lastRepliesFetchMs.find(pairKey);
				if (it != st.lastRepliesFetchMs.end()
					&& (nowMs - it->second) < kRepliesFetchCooldownMs) {
					continue;
				}
			}
			st.lastRepliesFetchMs[pairKey] = nowMs;
		}
		const auto altRepliesPeer = altSession->data().peer(
			RepliesPeerIdFor(altSession));
		altSession->api().request(MTPmessages_GetHistory(
			altRepliesPeer->input(),
			MTP_int(0),
			MTP_int(0),
			MTP_int(0),
			MTP_int(kRepliesFetchLimit),
			MTP_int(0),
			MTP_int(0),
			MTP_long(0)
		)).done(crl::guard(altSession, [=](const MTPmessages_Messages &result) {
			const auto liveTarget = getSession(static_cast<ID>(targetUid));
			if (!liveTarget) {
				return;
			}
			const auto latestCfg = GetConfig();
			if (!latestCfg.enabled || !latestCfg.aggregateReplies) {
				return;
			}
			const auto liveHistory = liveTarget->data().historyLoaded(
				RepliesPeerIdFor(liveTarget));
			if (!liveHistory || !liveHistory->loadedAtBottom()) {
				return;
			}
			auto fullPeerBudget = 5;
			struct PendingReply {
				MsgId savedMsgId = 0;
				TimeId date = 0;
				PeerId fromPeerId = 0;
				QString senderName;
				QString text;
				MTPVector<MTPMessageEntity> entities;
				bool hasEntities = false;
				MTPMessageReplyHeader replyHeader;
			};
			auto pendingByChannel = std::map<ChannelData*, std::vector<PendingReply>>();
			const auto processList = [&](
					const QVector<MTPMessage> &messages,
					const MTPVector<MTPChat> &chats,
					const MTPVector<MTPUser> &users) {
				altSession->data().processUsers(users);
				altSession->data().processChats(chats);
				for (auto i = messages.size(); i > 0; --i) {
					const auto &raw = messages[i - 1];
					if (raw.type() != mtpc_message) {
						continue;
					}
					const auto &d = raw.c_message();
					const auto fwd = d.vfwd_from();
					if (!fwd) {
						continue;
					}
					const auto &fd = fwd->data();
					const auto savedPeerMtp = fd.vsaved_from_peer();
					const auto savedMsgIdMtp = fd.vsaved_from_msg_id();
					if (!savedPeerMtp || !savedMsgIdMtp) {
						continue;
					}
					const auto savedPeerId = peerFromMTP(*savedPeerMtp);
					const auto savedMsgId = MsgId(savedMsgIdMtp->v);
					const auto targetSavedPeer = ResolveTargetDiscussionPeer(
						liveTarget,
						altSession,
						savedPeerId,
						&fullPeerBudget);
					if (!targetSavedPeer) {
						continue;
					}
					auto fromPeerId = PeerId(0);
					auto senderName = QString();
					if (const auto fromMtp = fd.vfrom_id()) {
						fromPeerId = peerFromMTP(*fromMtp);
						if (const auto p = altSession->data().peerLoaded(fromPeerId)) {
							senderName = p->name();
						}
					}
					if (senderName.isEmpty()) {
						if (const auto nameMtp = fd.vfrom_name()) {
							senderName = qs(*nameMtp);
						}
					}
					const auto entitiesPtr = d.ventities();
					const auto replyHeader = BuildTargetReplyHeader(
						targetSavedPeer,
						d.vreply_to());
					if (fromPeerId && !liveTarget->data().peerLoaded(fromPeerId)) {
						pendingByChannel[targetSavedPeer].push_back(PendingReply{
							.savedMsgId = savedMsgId,
							.date = d.vdate().v,
							.fromPeerId = fromPeerId,
							.senderName = senderName,
							.text = qs(d.vmessage()),
							.entities = entitiesPtr
								? *entitiesPtr
								: MTPVector<MTPMessageEntity>(),
							.hasEntities = (entitiesPtr != nullptr),
							.replyHeader = replyHeader,
						});
					} else {
						InjectAggregatedReply(
							liveHistory,
							altSession,
							targetSavedPeer,
							savedMsgId,
							d.vdate().v,
							fromPeerId,
							senderName,
							qs(d.vmessage()),
							entitiesPtr
								? *entitiesPtr
								: MTPVector<MTPMessageEntity>(),
							entitiesPtr != nullptr,
							replyHeader);
					}
				}
			};
			result.match([&](const MTPDmessages_messages &data) {
				processList(
					data.vmessages().v,
					data.vchats(),
					data.vusers());
			}, [&](const MTPDmessages_messagesSlice &data) {
				processList(
					data.vmessages().v,
					data.vchats(),
					data.vusers());
			}, [&](const MTPDmessages_channelMessages &data) {
				processList(
					data.vmessages().v,
					data.vchats(),
					data.vusers());
			}, [](const MTPDmessages_messagesNotModified &) {
			});
			for (auto &[ch, items] : pendingByChannel) {
				auto inputIds = QVector<MTPInputMessage>();
				inputIds.reserve(int(items.size()));
				for (const auto &it : items) {
					inputIds.push_back(MTP_inputMessageID(MTP_int(it.savedMsgId.bare)));
				}
				const auto channelId = peerToChannel(ch->id);
				const auto itemsShared = std::make_shared<std::vector<PendingReply>>(
					std::move(items));
				const auto flushPending = [=] {
					const auto t = getSession(static_cast<ID>(targetUid));
					const auto a = getSession(static_cast<ID>(altUid));
					if (!t || !a) {
						return;
					}
					const auto h = t->data().historyLoaded(RepliesPeerIdFor(t));
					const auto targetCh = t->data().channelLoaded(channelId);
					if (!h || !targetCh) {
						return;
					}
					for (const auto &it : *itemsShared) {
						InjectAggregatedReply(
							h,
							a,
							targetCh,
							it.savedMsgId,
							it.date,
							it.fromPeerId,
							it.senderName,
							it.text,
							it.entities,
							it.hasEntities,
							it.replyHeader);
					}
				};
				liveTarget->api().request(MTPchannels_GetMessages(
					ch->inputChannel(),
					MTP_vector<MTPInputMessage>(std::move(inputIds))
				)).done(crl::guard(liveTarget, [=](const MTPmessages_Messages &res) {
					res.match([&](const MTPDmessages_channelMessages &d) {
						liveTarget->data().processUsers(d.vusers());
						liveTarget->data().processChats(d.vchats());
					}, [&](const MTPDmessages_messages &d) {
						liveTarget->data().processUsers(d.vusers());
						liveTarget->data().processChats(d.vchats());
					}, [&](const MTPDmessages_messagesSlice &d) {
						liveTarget->data().processUsers(d.vusers());
						liveTarget->data().processChats(d.vchats());
					}, [](const MTPDmessages_messagesNotModified &) {
					});
					flushPending();
				})).fail(crl::guard(liveTarget, [=] {
					flushPending();
				})).send();
			}
			if (fullPeerBudget < 5 && !force) {
				base::call_delayed(1500, liveTarget, [=] {
					if (const auto h = liveTarget->data().historyLoaded(
							RepliesPeerIdFor(liveTarget))) {
						SyncAggregatedReplies(h, true);
					}
				});
			}
		})).send();
	}
}

} // namespace

void ClearAggregatedRepliesForAllAccounts() {
	std::map<uint64, std::vector<MsgId>> toDelete;
	{
		auto &st = GetState();
		std::lock_guard<std::mutex> lock(st.mutex);
		toDelete = std::move(st.aggregatedReplyLocalIds);
		st.aggregatedReplyLocalIds.clear();
		st.aggregatedReplyKeys.clear();
		st.lastRepliesFetchMs.clear();
	}
	for (const auto &[uid, ids] : toDelete) {
		const auto session = getSession(static_cast<ID>(uid));
		if (!session) {
			continue;
		}
		const auto repliesPeerId = RepliesPeerIdFor(session);
		for (const auto localId : ids) {
			if (const auto item = session->data().message(repliesPeerId, localId)) {
				item->destroy();
			}
		}
	}
}

void SyncAggregatedRepliesForAllAccounts() {
	for (const auto &[index, account] : Core::App().domain().accounts()) {
		if (const auto session = account->maybeSession()) {
			if (const auto history = session->data().historyLoaded(
					RepliesPeerIdFor(session))) {
				if (history->loadedAtBottom()) {
					SyncAggregatedReplies(history, true);
				}
			}
		}
	}
}

void OnRepliesChatOpened(not_null<History*> history) {
	SyncAggregatedReplies(history, false);
}

void OnRepliesMessageAdded(
		not_null<History*> history,
		not_null<HistoryItem*> item,
		NewMessageType type) {
	if (item->isLocal() || !history->peer->isRepliesChat()) {
		return;
	}
	const auto cfg = GetConfig();
	if (!cfg.enabled || !cfg.aggregateReplies) {
		return;
	}
	if (history->loadedAtBottom()) {
		SyncAggregatedReplies(history, false);
	}
	if (type != NewMessageType::Unread) {
		return;
	}
	const auto fwd = item->Get<HistoryMessageForwarded>();
	if (!fwd || !fwd->savedFromPeer || !fwd->savedFromMsgId) {
		return;
	}
	const auto altSession = &history->session();
	const auto savedPeerId = fwd->savedFromPeer->id;
	const auto savedMsgId = fwd->savedFromMsgId;
	const auto fromPeerId = fwd->originalSender
		? fwd->originalSender->id
		: PeerId(0);
	const auto senderName = fwd->originalSender
		? fwd->originalSender->name()
		: (fwd->originalHiddenSenderInfo
			? fwd->originalHiddenSenderInfo->name
			: QString());
	const auto text = item->originalText();
	const auto date = item->date();
	const auto altUid = altSession->userId().bare;
	for (const auto &[index, account] : Core::App().domain().accounts()) {
		const auto targetSession = account->maybeSession();
		if (!targetSession || targetSession == altSession) {
			continue;
		}
		const auto targetHistory = targetSession->data().historyLoaded(
			RepliesPeerIdFor(targetSession));
		if (!targetHistory || !targetHistory->loadedAtBottom()) {
			continue;
		}
		auto fullPeerBudget = 1;
		const auto targetSavedPeer = ResolveTargetDiscussionPeer(
			targetSession,
			altSession,
			savedPeerId,
			&fullPeerBudget);
		if (!targetSavedPeer) {
			if (fullPeerBudget < 1) {
				base::call_delayed(1500, targetSession, [=] {
					if (const auto h = targetSession->data().historyLoaded(
							RepliesPeerIdFor(targetSession))) {
						SyncAggregatedReplies(h, true);
					}
				});
			}
			continue;
		}
		const auto mtpEntities = Api::EntitiesToMTP(
			targetSession,
			text.entities,
			Api::ConvertOption::SkipLocal);
		const auto replyHeader = BuildTargetReplyHeaderFromItem(
			targetSession,
			targetSavedPeer,
			item);
		if (fromPeerId && !targetSession->data().peerLoaded(fromPeerId)) {
			const auto targetUid = targetSession->userId().bare;
			const auto channelId = peerToChannel(targetSavedPeer->id);
			const auto flushOne = [=] {
				const auto t = getSession(static_cast<ID>(targetUid));
				const auto a = getSession(static_cast<ID>(altUid));
				if (!t || !a) {
					return;
				}
				const auto h = t->data().historyLoaded(RepliesPeerIdFor(t));
				const auto ch = t->data().channelLoaded(channelId);
				if (!h || !ch) {
					return;
				}
				InjectAggregatedReply(
					h,
					a,
					ch,
					savedMsgId,
					date,
					fromPeerId,
					senderName,
					text.text,
					mtpEntities,
					!mtpEntities.v.isEmpty(),
					replyHeader);
			};
			targetSession->api().request(MTPchannels_GetMessages(
				targetSavedPeer->inputChannel(),
				MTP_vector<MTPInputMessage>(1, MTP_inputMessageID(MTP_int(savedMsgId.bare)))
			)).done(crl::guard(targetSession, [=](const MTPmessages_Messages &res) {
				res.match([&](const MTPDmessages_channelMessages &d) {
					targetSession->data().processUsers(d.vusers());
					targetSession->data().processChats(d.vchats());
				}, [&](const MTPDmessages_messages &d) {
					targetSession->data().processUsers(d.vusers());
					targetSession->data().processChats(d.vchats());
				}, [&](const MTPDmessages_messagesSlice &d) {
					targetSession->data().processUsers(d.vusers());
					targetSession->data().processChats(d.vchats());
				}, [](const MTPDmessages_messagesNotModified &) {
				});
				flushOne();
			})).fail(crl::guard(targetSession, [=] {
				flushOne();
			})).send();
		} else {
			InjectAggregatedReply(
				targetHistory,
				altSession,
				targetSavedPeer,
				savedMsgId,
				date,
				fromPeerId,
				senderName,
				text.text,
				mtpEntities,
				!mtpEntities.v.isEmpty(),
				replyHeader);
		}
	}
}

namespace {

[[nodiscard]] bool IsSupportedMentionGroup(
		not_null<PeerData*> peer,
		const Config &cfg) {
	if (const auto channel = peer->asChannel()) {
		return channel->isMegagroup()
			&& channel->amIn()
			&& IsSupportedChannel(channel, cfg);
	}
	if (const auto chat = peer->asChat()) {
		return chat->amIn();
	}
	return false;
}

[[nodiscard]] bool IsAltSessionInGroup(
		not_null<Main::Session*> session,
		PeerId peerId) {
	if (peerIsChannel(peerId)) {
		const auto altChannel = session->data().channelLoaded(
			peerToChannel(peerId));
		return altChannel && altChannel->amIn();
	}
	if (peerIsChat(peerId)) {
		const auto altChat = session->data().chatLoaded(peerToChat(peerId));
		return altChat && altChat->amIn();
	}
	return false;
}

[[nodiscard]] Data::ForumTopic *ResolveAltTopic(
		not_null<Main::Session*> session,
		PeerId peerId,
		MsgId topicRootId) {
	if (!topicRootId || !peerIsChannel(peerId)) {
		return nullptr;
	}
	const auto altChannel = session->data().channelLoaded(
		peerToChannel(peerId));
	return (altChannel && altChannel->forum())
		? altChannel->forum()->topicFor(topicRootId)
		: nullptr;
}

} // namespace

bool HasAltUnreadMentions(not_null<const Data::Thread*> thread) {
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return false;
	}
	const auto history = thread->owningHistory();
	const auto peer = history->peer;
	if (!IsSupportedMentionGroup(peer, cfg)) {
		return false;
	}
	const auto topic = thread->asTopic();
	const auto viewerUid = history->session().userId().bare;
	const auto peerId = peer->id;
	for (const auto session : ListEligibleSessions(cfg, viewerUid)) {
		if (session->userId().bare == viewerUid
			|| !IsAltSessionInGroup(session, peerId)) {
			continue;
		}
		if (topic) {
			const auto altTopic = ResolveAltTopic(
				session,
				peerId,
				topic->rootId());
			if (altTopic && altTopic->unreadMentions().has()) {
				return true;
			}
			continue;
		}
		if (peerIsChannel(peerId)) {
			if (const auto altChannel = session->data().channelLoaded(
					peerToChannel(peerId))) {
				if (const auto altForum = altChannel->forum()) {
					if (altForum->topicsList()->visibleUnreadState().mentions > 0) {
						return true;
					}
				}
			}
		}
		if (const auto altHistory = session->data().historyLoaded(peerId)) {
			if (altHistory->unreadMentions().has()) {
				return true;
			}
		}
	}
	return false;
}

void PreloadAltUnreadMentions(not_null<Data::Thread*> thread) {
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return;
	}
	const auto history = thread->owningHistory();
	const auto peer = history->peer;
	if (!IsSupportedMentionGroup(peer, cfg)) {
		return;
	}
	const auto topic = thread->asTopic();
	const auto viewerUid = history->session().userId().bare;
	const auto peerId = peer->id;
	for (const auto session : ListEligibleSessions(cfg, viewerUid)) {
		if (session->userId().bare == viewerUid
			|| !IsAltSessionInGroup(session, peerId)) {
			continue;
		}
		Data::Thread *altThread = topic
			? static_cast<Data::Thread*>(
				ResolveAltTopic(session, peerId, topic->rootId()))
			: static_cast<Data::Thread*>(
				session->data().historyLoaded(peerId));
		if (altThread && altThread->unreadMentions().has()) {
			session->api().unreadThings().preloadEnough(altThread);
		}
	}
}

AltUnreadMentionsInfo GetAltUnreadMentions(
		not_null<const Data::Thread*> thread) {
	AltUnreadMentionsInfo result;
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return result;
	}
	const auto history = thread->owningHistory();
	const auto peer = history->peer;
	if (!IsSupportedMentionGroup(peer, cfg)) {
		return result;
	}
	const auto topic = thread->asTopic();
	const auto viewerUid = history->session().userId().bare;
	const auto peerId = peer->id;
	const auto &ownIds = thread->unreadMentionsIds();
	base::flat_set<MsgId> uniqueAltIds;
	for (const auto session : ListEligibleSessions(cfg, viewerUid)) {
		if (session->userId().bare == viewerUid
			|| !IsAltSessionInGroup(session, peerId)) {
			continue;
		}
		const Data::Thread *altThread = topic
			? static_cast<const Data::Thread*>(
				ResolveAltTopic(session, peerId, topic->rootId()))
			: static_cast<const Data::Thread*>(
				session->data().historyLoaded(peerId));
		if (!altThread || !altThread->unreadMentions().has()) {
			continue;
		}
		const auto altTotal = altThread->unreadMentions().count(0);
		const auto &altIds = altThread->unreadMentionsIds();
		auto overlap = 0;
		for (const auto id : altIds) {
			if (ownIds.contains(id) || !uniqueAltIds.emplace(id).second) {
				++overlap;
			}
		}
		result.count += std::max(0, altTotal - overlap);
	}
	result.loadedCount = static_cast<int>(uniqueAltIds.size());
	result.count = std::max(result.count, result.loadedCount);
	if (!uniqueAltIds.empty()) {
		result.minLoaded = *uniqueAltIds.begin();
	}
	return result;
}

bool IsAltUnreadMention(not_null<const HistoryItem*> item) {
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return false;
	}
	const auto history = item->history();
	const auto peer = history->peer;
	if (!IsSupportedMentionGroup(peer, cfg)) {
		return false;
	}
	const auto viewerUid = history->session().userId().bare;
	const auto peerId = peer->id;
	const auto msgId = item->id;
	const auto topicRootId = item->topicRootId();
	for (const auto session : ListEligibleSessions(cfg, viewerUid)) {
		if (session->userId().bare == viewerUid
			|| !IsAltSessionInGroup(session, peerId)) {
			continue;
		}
		if (const auto altItem = session->data().message(peerId, msgId)) {
			if (altItem->isUnreadMention()) {
				return true;
			}
		}
		if (const auto altHistory = session->data().historyLoaded(peerId)) {
			if (altHistory->unreadMentionsIds().contains(msgId)) {
				return true;
			}
		}
		if (const auto altTopic = ResolveAltTopic(
				session,
				peerId,
				topicRootId)) {
			if (altTopic->unreadMentionsIds().contains(msgId)) {
				return true;
			}
		}
	}
	return false;
}

void MarkAltMentionRead(not_null<const HistoryItem*> item) {
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return;
	}
	const auto history = item->history();
	const auto peer = history->peer;
	if (!IsSupportedMentionGroup(peer, cfg)) {
		return;
	}
	const auto viewerUid = history->session().userId().bare;
	const auto peerId = peer->id;
	const auto msgId = item->id;
	const auto topicRootId = item->topicRootId();
	for (const auto session : ListEligibleSessions(cfg, viewerUid)) {
		if (session->userId().bare == viewerUid
			|| !IsAltSessionInGroup(session, peerId)) {
			continue;
		}
		const auto altHistory = session->data().historyLoaded(peerId);
		if (!altHistory) {
			continue;
		}
		const auto altTopic = ResolveAltTopic(session, peerId, topicRootId);
		const auto altItem = session->data().message(peerId, msgId);
		const auto isMention = (altItem && altItem->isUnreadMention())
			|| altHistory->unreadMentionsIds().contains(msgId)
			|| (altTopic && altTopic->unreadMentionsIds().contains(msgId));
		if (!isMention) {
			continue;
		}
		if (altItem) {
			altItem->markMediaAndMentionRead();
		} else {
			altHistory->unreadMentions().erase(msgId);
			altHistory->updateChatListEntry();
			if (altTopic) {
				altTopic->unreadMentions().erase(msgId);
				altTopic->updateChatListEntry();
			}
		}
		const auto ids = MTP_vector<MTPint>(1, MTP_int(msgId));
		if (peerIsChannel(peerId)) {
			if (const auto altChannel = session->data().channelLoaded(
					peerToChannel(peerId))) {
				session->api().request(MTPchannels_ReadMessageContents(
					altChannel->inputChannel(),
					ids
				)).send();
			}
		} else {
			session->api().request(MTPmessages_ReadMessageContents(
				ids
			)).done([=](const MTPmessages_AffectedMessages &result) {
				const auto &data = result.c_messages_affectedMessages();
				session->updates().updateAndApply(
					data.vpts().v,
					data.vpts_count().v);
			}).send();
		}
	}
}

void NotifyAltUnreadMentionsChanged(not_null<Data::Thread*> altThread) {
	const auto cfg = GetConfig();
	if (!cfg.enabled) {
		return;
	}
	const auto altHistory = altThread->owningHistory();
	const auto peer = altHistory->peer;
	if (!IsSupportedMentionGroup(peer, cfg)) {
		return;
	}
	const auto altUid = altHistory->session().userId().bare;
	if (cfg.excludedUserIds.contains(altUid)) {
		return;
	}
	const auto peerId = peer->id;
	const auto altTopic = altThread->asTopic();
	const auto topicRootId = altTopic ? altTopic->rootId() : MsgId(0);
	for (const auto session : ListEligibleSessions(cfg)) {
		if (session->userId().bare == altUid
			|| !IsAltSessionInGroup(session, peerId)) {
			continue;
		}
		if (const auto viewerHistory = session->data().historyLoaded(peerId)) {
			viewerHistory->updateChatListEntry();
			session->changes().historyUpdated(
				viewerHistory,
				Data::HistoryUpdate::Flag::UnreadMentions);
		}
		if (const auto viewerTopic = ResolveAltTopic(
				session,
				peerId,
				topicRootId)) {
			viewerTopic->updateChatListEntry();
			session->changes().topicUpdated(
				viewerTopic,
				Data::TopicUpdate::Flag::UnreadMentions);
		}
	}
}

QString ReadSimpleLogs(int limit) {
	QFile f(LogPath());
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
		return tr::ayu_CommentRelayNoLogs(tr::now);
	}
	std::deque<QString> tail;
	QTextStream in(&f);
	while (!in.atEnd()) {
		const auto line = in.readLine().trimmed();
		if (!line.isEmpty()) {
			tail.push_back(line);
			if (static_cast<int>(tail.size()) > limit) {
				tail.pop_front();
			}
		}
	}
	if (tail.empty()) {
		return tr::ayu_CommentRelayNoLogs(tr::now);
	}
	QStringList out;
	for (auto it = tail.rbegin(); it != tail.rend(); ++it) {
		out.push_back(*it);
	}
	return out.join(u"\n"_q);
}

} // namespace CommentRelay
