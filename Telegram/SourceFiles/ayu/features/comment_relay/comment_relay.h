#pragma once

#include "api/api_common.h"
#include "api/api_media.h"
#include "base/flat_map.h"
#include "data/data_msg_id.h"
#include "data/data_peer_id.h"
#include "history/history_item.h"

#include <QString>
#include <QVector>
#include <map>
#include <memory>
#include <vector>

class ChannelData;
class DocumentData;
class History;
class PeerData;
class PhotoData;
enum class NewMessageType;
enum class SendMediaType;
struct HistoryTranscription;
struct SendingAlbum;

namespace Data {
struct MessageReaction;
struct ReactionId;
struct RecentReaction;
class Thread;
struct WebPageDraft;
} // namespace Data

namespace Main {
struct SendAsPeer;
} // namespace Main

namespace MTP {
class Error;
} // namespace MTP

namespace Media::Encode {
struct VideoSource;
} // namespace Media::Encode

namespace Ui {
struct PreparedList;
} // namespace Ui

namespace CommentRelay {

struct Config {
	bool enabled = true;
	bool rightAlignRelayed = true;
	bool showAltNameInBubble = true;
	bool aggregateReplies = false;
	QVector<uint64> excludedUserIds;
	std::map<std::pair<uint64, uint64>, uint64> chatAccount;
	QVector<uint64> excludeGroups;
};

[[nodiscard]] Config GetConfig();
void SetConfig(const Config &cfg);
[[nodiscard]] rpl::producer<> ConfigUpdates();

[[nodiscard]] bool IsActive();
[[nodiscard]] bool IsTargetChannel(ChannelData *channel, MsgId topicRootId = 0);
[[nodiscard]] bool ShouldBypassJoinToSend(
	ChannelData *channel,
	MsgId topicRootId = 0);
[[nodiscard]] ChannelData *ResolveAltChannelForUi(
	ChannelData *mainChannel,
	MsgId topicRootId = 0,
	Fn<void()> onResolved = nullptr);
[[nodiscard]] bool AllAccountsNeedJoin(
	ChannelData *mainChannel,
	MsgId topicRootId = 0,
	Fn<void()> onStateChanged = nullptr);
[[nodiscard]] bool AccountNeedsJoin(
	not_null<PeerData*> targetPeer,
	not_null<PeerData*> sendAsPeer);
[[nodiscard]] bool IsAccountAnonymousAdmin(
	not_null<PeerData*> targetPeer,
	not_null<PeerData*> sendAsPeer);
[[nodiscard]] bool IsActiveSenderAnonymous(
	ChannelData *channel,
	MsgId topicRootId = 0);
void JoinAsAccount(
	not_null<ChannelData*> mainChannel,
	not_null<PeerData*> sendAsPeer,
	MsgId topicRootId = 0,
	Fn<void()> onDone = nullptr);

// Merged Send-As switcher integration.
[[nodiscard]] bool ShouldShowMergedSendAs(not_null<PeerData*> peer);
[[nodiscard]] std::vector<Main::SendAsPeer> BuildSendAsList(
	not_null<PeerData*> peer,
	const std::vector<Main::SendAsPeer> &nativeList);
[[nodiscard]] not_null<PeerData*> ResolveSendAsPeer(
	not_null<PeerData*> peer,
	const std::vector<Main::SendAsPeer> &nativeList,
	PeerId nativeChosen);
// Returns true if handled locally (do not send alt peer to main session).
[[nodiscard]] bool HandleSendAsSelection(
	not_null<PeerData*> peer,
	not_null<PeerData*> chosen);

// Inbound rewrite (called from HistoryItem constructor).
[[nodiscard]] MessageFlags RewriteFlags(
	not_null<History*> history,
	PeerId rawFrom,
	MessageFlags flags);
[[nodiscard]] PeerId RewriteFrom(
	not_null<History*> history,
	MsgId id,
	PeerId rawFrom);
[[nodiscard]] bool IsRelayed(not_null<const HistoryItem*> item);
[[nodiscard]] bool ShouldRightAlign(not_null<const HistoryItem*> item);
[[nodiscard]] bool ShouldShowAltName(not_null<const HistoryItem*> item);
[[nodiscard]] std::optional<bool> IsRelayedMessageUnread(
	not_null<const HistoryItem*> item);
void NotifyAltOutboxRead(not_null<History*> altHistory);
[[nodiscard]] bool TryRelayReadParticipants(
	not_null<HistoryItem*> item,
	Fn<void(const MTPVector<MTPReadParticipantDate> &)> done,
	Fn<void()> fail);
[[nodiscard]] bool ApplyAltReactions(
	not_null<HistoryItem*> item,
	std::vector<Data::MessageReaction> &list,
	base::flat_map<Data::ReactionId, std::vector<Data::RecentReaction>> &recent);
[[nodiscard]] PeerData *ResolveReactionPeer(not_null<HistoryItem*> item);

// Outbound relay hooks. Return true if intercepted (handled or refused with toast).
[[nodiscard]] bool ShouldSuppressTyping(
	not_null<History*> history,
	MsgId topMsgId);
[[nodiscard]] bool TryRelayReaction(
	not_null<HistoryItem*> item,
	bool addToRecent);
[[nodiscard]] bool TryRelayBotCallback(
	not_null<HistoryItem*> item,
	const QByteArray &data,
	Fn<void(const MTPmessages_BotCallbackAnswer &)> done,
	Fn<void(const MTP::Error &)> fail);
[[nodiscard]] bool TryRelayMessage(Api::MessageToSend &message);

[[nodiscard]] bool TryRelaySendFiles(
	Ui::PreparedList &&list,
	SendMediaType type,
	std::shared_ptr<SendingAlbum> album,
	const Api::SendAction &action);

[[nodiscard]] bool TryRelaySendVoice(
	QByteArray result,
	VoiceWaveform waveform,
	crl::time duration,
	bool video,
	Api::RoundVideoSource videoSource,
	rpl::producer<HistoryTranscription> transcription,
	const Api::SendAction &action);

[[nodiscard]] bool TryRelayExistingDocument(
	Api::MessageToSend &message,
	not_null<DocumentData*> document);

[[nodiscard]] bool TryRelayExistingPhoto(
	Api::MessageToSend &message,
	not_null<PhotoData*> photo);

[[nodiscard]] bool TryRelayEditMessage(
	not_null<HistoryItem*> item,
	const TextWithEntities &text,
	const Data::WebPageDraft &webpage,
	Api::SendOptions options,
	Fn<void(mtpRequestId)> done,
	Fn<void(const QString &, mtpRequestId)> fail);

[[nodiscard]] bool TryRelayDeleteMessages(
	not_null<History*> history,
	const QVector<MTPint> &ids,
	QVector<MTPint> &remainingIds);

// Multi-account Replies aggregation.
void OnRepliesChatOpened(not_null<History*> history);
void OnRepliesMessageAdded(
	not_null<History*> history,
	not_null<HistoryItem*> item,
	NewMessageType type);

struct AltUnreadMentionsInfo {
	int count = 0;
	int loadedCount = 0;
	MsgId minLoaded = 0;
};

[[nodiscard]] bool HasAltUnreadMentions(not_null<const Data::Thread*> thread);
void PreloadAltUnreadMentions(not_null<Data::Thread*> thread);
[[nodiscard]] AltUnreadMentionsInfo GetAltUnreadMentions(
	not_null<const Data::Thread*> thread);
[[nodiscard]] bool IsAltUnreadMention(not_null<const HistoryItem*> item);
void MarkAltMentionRead(not_null<const HistoryItem*> item);
void NotifyAltUnreadMentionsChanged(not_null<Data::Thread*> altThread);

// Simplified log viewer (last `limit` lines, no message text or usernames).
[[nodiscard]] QString ReadSimpleLogs(int limit = 30);

} // namespace CommentRelay
