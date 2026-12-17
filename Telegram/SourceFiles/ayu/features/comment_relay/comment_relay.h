#pragma once

#include "api/api_common.h"
#include "data/data_msg_id.h"
#include "data/data_peer_id.h"
#include "history/history_item.h"

#include <QString>
#include <QVector>
#include <memory>

class ChannelData;
class DocumentData;
class History;
class PhotoData;
enum class SendMediaType;
struct SendingAlbum;

namespace Data {
struct WebPageDraft;
} // namespace Data

namespace Media::Encode {
struct VideoSource;
} // namespace Media::Encode

namespace Ui {
struct PreparedList;
} // namespace Ui

namespace CommentRelay {

struct Config {
	bool enabled = true;
	uint64 mainUserId = 0;
	uint64 altUserId = 0;
	bool autoComments = true;
	bool onlyJoinToSend = true;
	bool skipAdminGroups = true;
	QString relayMark = u"↪"_q;
	QVector<uint64> groups;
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
[[nodiscard]] bool AltNeedsJoinGroup(
	ChannelData *mainChannel,
	MsgId topicRootId = 0,
	Fn<void()> onStateChanged = nullptr);
void JoinAltChannel(
	not_null<ChannelData*> mainChannel,
	MsgId topicRootId = 0,
	Fn<void()> onDone = nullptr);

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

// Outbound text/reply relay (called from ApiWrap::sendMessage).
// Returns true if the message was intercepted (handled or refused with toast).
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
	std::shared_ptr<Media::Encode::VideoSource> videoSource,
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

// Simplified log viewer (last `limit` lines, no message text or usernames).
[[nodiscard]] QString ReadSimpleLogs(int limit = 30);

} // namespace CommentRelay
