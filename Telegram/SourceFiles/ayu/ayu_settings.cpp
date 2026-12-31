// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ayu_settings.h"
#include "ayu/ayu_mod_settings.h"
#include "ayu/ayu_unread_indicators.h"

#include "ayu/features/filters/filters_cache_controller.h"
#include "ayu/features/streamer_mode/streamer_mode.h"
#include "ayu/features/translator/ayu_translator.h"
#include "ayu/ui/ayu_logo.h"
#include "ayu/ayu_ui_settings.h"
#include "ayu/ayu_worker.h"
#include "core/application.h"
#include "core/launcher.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "platform/platform_translate_provider.h"
#include "rpl/combine.h"
#include "window/window_controller.h"
#include "lang_auto.h"
#include "tray.h"

#include <algorithm>
#include <map>

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSaveFile>
#include <QtCore/QtEndian>
#include <QtGui/QFont>
#include <QtGui/QFontDatabase>
#include <QtWidgets/QApplication>

using json = nlohmann::json;

namespace {

[[nodiscard]] QString SettingsPath() {
	return cWorkingDir() + u"tdata/ayu_settings.json"_q;
}

void RepaintApp() {
	for (const auto widget : QApplication::allWidgets()) {
		widget->update();
	}
}

template <typename Type>
[[nodiscard]] Type ValueOr(
		const json &j,
		const char *key,
		const Type &fallback) {
	const auto i = j.find(key);
	if (i == j.end()) {
		return fallback;
	}
	try {
		return i->get<Type>();
	} catch (...) {
		return fallback;
	}
}

std::set<uint64> gUnreadIndicatorsDisabled;
std::set<uint64> gArchiveUnreadIndicatorsDisabled;
rpl::event_stream<> gArchiveUnreadIndicatorsUpdates;
bool gTwitterFixupxIv = true;
QString gFxEmbedTwitterDomain = u"i.fixupx.com"_q;
bool gFxEmbedBlueskyIv = true;
QString gFxEmbedBlueskyDomain = u"i.fxbsky.app"_q;
QString gFxEmbedTranslateLang;
bool gFxEmbedResolveTco = true;
rpl::event_stream<> gFxEmbedSettingsUpdates;
bool gCollapseTopBarActions = false;
rpl::event_stream<bool> gCollapseTopBarActionsUpdates;
bool gComposeBarCustomLayout = false;
bool gComposeBarHideSendWhenEmpty = true;
bool gComposeBarSendAsInSendSlot = false;
std::vector<QString> gComposeBarOrder;
rpl::event_stream<> gComposeBarLayoutUpdates;
std::vector<QString> gCustomFontFiles;
rpl::event_stream<> gCustomFontFilesUpdates;
base::flat_map<QString, QString> gCustomFontFamilyCache;
std::map<std::string, std::vector<int>> gCustomFontFileWeights;
std::map<std::string, int> gCustomFontFileRoles;
std::map<std::string, bool> gCustomFontFileSyntheticBold;
bool gGithubAutoCheckUpdates = true;
QString gGithubUpdateIgnoredTag;
QString gGithubUpdateEtag;

bool PatchSfntFvarWeight(
		QByteArray &data,
		uint32 sfntOffset,
		int regularWeight,
		int boldWeight) {
	const auto size = uint32(data.size());
	if (sfntOffset + 12 > size) {
		return false;
	}
	const auto raw = reinterpret_cast<uchar*>(data.data());
	const auto readU16 = [&](uint32 off) -> uint16 {
		return qFromBigEndian<quint16>(raw + off);
	};
	const auto readU32 = [&](uint32 off) -> uint32 {
		return qFromBigEndian<quint32>(raw + off);
	};
	const auto writeU32 = [&](uint32 off, uint32 val) {
		qToBigEndian<quint32>(val, raw + off);
	};

	const auto numTables = readU16(sfntOffset + 4);
	if (sfntOffset + 12 + uint32(numTables) * 16 > size) {
		return false;
	}
	auto fvarRecOff = uint32(0);
	auto fvarOff = uint32(0);
	auto fvarLen = uint32(0);
	for (uint16 i = 0; i < numTables; ++i) {
		const auto rec = sfntOffset + 12 + uint32(i) * 16;
		if (readU32(rec) == 0x66766172u) { // 'fvar'
			fvarRecOff = rec;
			fvarOff = readU32(rec + 8);
			fvarLen = readU32(rec + 12);
			break;
		}
	}
	if (!fvarOff || fvarLen < 16 || fvarOff + fvarLen > size) {
		return false;
	}
	const auto axesOffset = readU16(fvarOff + 4);
	const auto axisCount = readU16(fvarOff + 8);
	const auto axisSize = readU16(fvarOff + 10);
	const auto instanceCount = readU16(fvarOff + 12);
	const auto instanceSize = readU16(fvarOff + 14);
	if (axisSize < 20 || !axisCount) {
		return false;
	}
	const auto axesStart = fvarOff + axesOffset;
	const auto instancesStart = axesStart + uint32(axisCount) * axisSize;
	if (instancesStart + uint32(instanceCount) * instanceSize > fvarOff + fvarLen) {
		return false;
	}

	auto wghtIdx = -1;
	auto minW = 100;
	auto maxW = 900;
	auto wghtAxisOff = uint32(0);
	for (uint16 i = 0; i < axisCount; ++i) {
		const auto off = axesStart + uint32(i) * axisSize;
		if (readU32(off) == 0x77676874u) { // 'wght'
			wghtIdx = i;
			wghtAxisOff = off;
			minW = int(int32(readU32(off + 4)) >> 16);
			maxW = int(int32(readU32(off + 12)) >> 16);
			break;
		}
	}
	if (wghtIdx < 0 || minW > maxW) {
		return false;
	}
	const auto regW = std::clamp(
		regularWeight > 0 ? regularWeight : 400,
		minW,
		maxW);
	const auto bldW = std::clamp(
		boldWeight > 0 ? boldWeight : std::min(900, regW + 200),
		minW,
		maxW);

	writeU32(wghtAxisOff + 8, uint32(regW) << 16);

	if (instanceSize >= 4 + uint32(wghtIdx + 1) * 4) {
		for (uint16 i = 0; i < instanceCount; ++i) {
			const auto coordOff = instancesStart
				+ uint32(i) * instanceSize
				+ 4
				+ uint32(wghtIdx) * 4;
			const auto origW = int(int32(readU32(coordOff)) >> 16);
			writeU32(coordOff, uint32(origW <= 450 ? regW : bldW) << 16);
		}
	}

	auto sum = uint32(0);
	const auto nLongs = (fvarLen + 3) / 4;
	for (uint32 i = 0; i < nLongs; ++i) {
		const auto pos = fvarOff + i * 4;
		if (pos + 4 <= size) {
			sum += readU32(pos);
		}
	}
	writeU32(fvarRecOff + 4, sum);
	return true;
}

void PatchVariableFontWeight(
		QByteArray &data,
		int regularWeight,
		int boldWeight) {
	if ((regularWeight <= 0 && boldWeight <= 0) || data.size() < 12) {
		return;
	}
	const auto raw = reinterpret_cast<const uchar*>(data.constData());
	const auto tag = qFromBigEndian<quint32>(raw);
	if (tag == 0x74746366u) { // 'ttcf'
		const auto numFonts = qFromBigEndian<quint32>(raw + 8);
		if (12 + numFonts * 4 <= uint32(data.size())) {
			for (uint32 i = 0; i < numFonts; ++i) {
				const auto off = qFromBigEndian<quint32>(raw + 12 + i * 4);
				PatchSfntFvarWeight(data, off, regularWeight, boldWeight);
			}
		}
	} else {
		PatchSfntFvarWeight(data, 0, regularWeight, boldWeight);
	}
}

uint32 ComputeSfntChecksum(const QByteArray &data, uint32 off, uint32 len) {
	const auto size = uint32(data.size());
	const auto raw = reinterpret_cast<const uchar*>(data.constData());
	auto sum = uint32(0);
	const auto nLongs = (len + 3) / 4;
	for (uint32 i = 0; i < nLongs; ++i) {
		const auto pos = off + i * 4;
		if (pos + 4 <= size) {
			sum += qFromBigEndian<quint32>(raw + pos);
		} else if (pos < size) {
			uchar buf[4] = { 0, 0, 0, 0 };
			for (uint32 j = 0; pos + j < size && j < 4; ++j) {
				buf[j] = raw[pos + j];
			}
			sum += qFromBigEndian<quint32>(buf);
		}
	}
	return sum;
}

QByteArray BuildSfntNameTable(const QString &family, bool asBold) {
	const auto sub = asBold ? u"Bold"_q : u"Regular"_q;
	const auto full = asBold ? (family + u" Bold"_q) : family;
	const auto ps = asBold ? (family + u"-Bold"_q) : (family + u"-Regular"_q);
	const std::pair<uint16, QString> entries[] = {
		{ 1, family },
		{ 2, sub },
		{ 4, full },
		{ 6, ps },
		{ 16, family },
		{ 17, sub },
	};
	struct NameRec {
		uint16 platformId;
		uint16 encodingId;
		uint16 languageId;
		uint16 nameId;
		QByteArray bytes;
	};
	std::vector<NameRec> recs;
	recs.reserve(std::size(entries) * 2);
	for (const auto &[id, str] : entries) {
		recs.push_back({ 1, 0, 0, id, str.toLatin1() });
	}
	for (const auto &[id, str] : entries) {
		QByteArray utf16;
		utf16.resize(str.size() * 2);
		for (int i = 0; i < str.size(); ++i) {
			qToBigEndian<quint16>(
				str[i].unicode(),
				reinterpret_cast<uchar*>(utf16.data()) + i * 2);
		}
		recs.push_back({ 3, 1, 0x0409, id, std::move(utf16) });
	}
	const auto count = uint16(recs.size());
	const auto stringOffset = uint16(6 + count * 12);
	auto storage = QByteArray();
	auto header = QByteArray(stringOffset, '\0');
	const auto h = reinterpret_cast<uchar*>(header.data());
	qToBigEndian<quint16>(0, h + 0);
	qToBigEndian<quint16>(count, h + 2);
	qToBigEndian<quint16>(stringOffset, h + 4);
	for (uint16 i = 0; i < count; ++i) {
		const auto recOff = 6 + uint32(i) * 12;
		const auto strOff = uint16(storage.size());
		const auto strLen = uint16(recs[i].bytes.size());
		qToBigEndian<quint16>(recs[i].platformId, h + recOff + 0);
		qToBigEndian<quint16>(recs[i].encodingId, h + recOff + 2);
		qToBigEndian<quint16>(recs[i].languageId, h + recOff + 4);
		qToBigEndian<quint16>(recs[i].nameId, h + recOff + 6);
		qToBigEndian<quint16>(strLen, h + recOff + 8);
		qToBigEndian<quint16>(strOff, h + recOff + 10);
		storage.append(recs[i].bytes);
	}
	return header + storage;
}

bool PatchSfntStaticStyle(
		QByteArray &data,
		uint32 sfntOffset,
		const QString &newFamily,
		bool asBold) {
	if (sfntOffset + 12 > uint32(data.size())) {
		return false;
	}
	const auto numTables = qFromBigEndian<quint16>(
		reinterpret_cast<const uchar*>(data.constData()) + sfntOffset + 4);
	if (sfntOffset + 12 + uint32(numTables) * 16 > uint32(data.size())) {
		return false;
	}

	auto os2RecOff = uint32(0);
	auto headRecOff = uint32(0);
	auto nameRecOff = uint32(0);
	for (uint16 i = 0; i < numTables; ++i) {
		const auto rec = sfntOffset + 12 + uint32(i) * 16;
		const auto tag = qFromBigEndian<quint32>(
			reinterpret_cast<const uchar*>(data.constData()) + rec);
		if (tag == 0x4F532F32u) { // 'OS/2'
			os2RecOff = rec;
		} else if (tag == 0x68656164u) { // 'head'
			headRecOff = rec;
		} else if (tag == 0x6E616D65u) { // 'name'
			nameRecOff = rec;
		}
	}

	if (os2RecOff) {
		const auto raw = reinterpret_cast<uchar*>(data.data());
		const auto off = qFromBigEndian<quint32>(raw + os2RecOff + 8);
		const auto len = qFromBigEndian<quint32>(raw + os2RecOff + 12);
		if (off + len <= uint32(data.size()) && len >= 64) {
			qToBigEndian<quint16>(asBold ? 700 : 400, raw + off + 4);
			auto sel = qFromBigEndian<quint16>(raw + off + 62);
			sel = uint16((sel & ~(0x0020u | 0x0040u))
				| (asBold ? 0x0020u : 0x0040u));
			qToBigEndian<quint16>(sel, raw + off + 62);
			const auto csum = ComputeSfntChecksum(data, off, len);
			qToBigEndian<quint32>(csum, raw + os2RecOff + 4);
		}
	}

	if (headRecOff) {
		const auto raw = reinterpret_cast<uchar*>(data.data());
		const auto off = qFromBigEndian<quint32>(raw + headRecOff + 8);
		const auto len = qFromBigEndian<quint32>(raw + headRecOff + 12);
		if (off + len <= uint32(data.size()) && len >= 46) {
			auto macStyle = qFromBigEndian<quint16>(raw + off + 44);
			macStyle = asBold
				? uint16(macStyle | 0x0001u)
				: uint16(macStyle & ~0x0001u);
			qToBigEndian<quint16>(macStyle, raw + off + 44);
			const auto csum = ComputeSfntChecksum(data, off, len);
			qToBigEndian<quint32>(csum, raw + headRecOff + 4);
		}
	}

	if (nameRecOff && !newFamily.isEmpty()) {
		const auto nameTable = BuildSfntNameTable(newFamily, asBold);
		while (data.size() % 4 != 0) {
			data.append('\0');
		}
		const auto newOff = uint32(data.size());
		const auto newLen = uint32(nameTable.size());
		data.append(nameTable);
		while (data.size() % 4 != 0) {
			data.append('\0');
		}
		const auto csum = ComputeSfntChecksum(data, newOff, newLen);
		const auto raw = reinterpret_cast<uchar*>(data.data());
		qToBigEndian<quint32>(csum, raw + nameRecOff + 4);
		qToBigEndian<quint32>(newOff, raw + nameRecOff + 8);
		qToBigEndian<quint32>(newLen, raw + nameRecOff + 12);
	}
	return true;
}

void PatchStaticFontStyle(
		QByteArray &data,
		const QString &newFamily,
		bool asBold) {
	if (data.size() < 12) {
		return;
	}
	const auto raw = reinterpret_cast<const uchar*>(data.constData());
	const auto tag = qFromBigEndian<quint32>(raw);
	if (tag == 0x74746366u) { // 'ttcf'
		const auto numFonts = qFromBigEndian<quint32>(raw + 8);
		if (12 + numFonts * 4 <= uint32(data.size())) {
			std::vector<uint32> offsets;
			offsets.reserve(numFonts);
			for (uint32 i = 0; i < numFonts; ++i) {
				offsets.push_back(qFromBigEndian<quint32>(raw + 12 + i * 4));
			}
			for (const auto off : offsets) {
				PatchSfntStaticStyle(data, off, newFamily, asBold);
			}
		}
	} else {
		PatchSfntStaticStyle(data, 0, newFamily, asBold);
	}
}

[[nodiscard]] json ReadSettingsJson() {
	auto file = QFile(SettingsPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return json();
	}
	const auto bytes = file.readAll();
	auto result = json::parse(bytes.cbegin(), bytes.cend(), nullptr, false);
	if (!result.is_object()) {
		LOG(("AyuGramSettings: failed to read settings file (not json-like)"));
		return json();
	}
	return result;
}

rpl::lifetime lifetime; // idk reactivity dies when placed in `GhostModeAccountSettings` as field

} // namespace

GhostModeAccountSettings::GhostModeAccountSettings() {
	rpl::combine(
		_sendReadMessages.value(),
		_sendReadMessagesLocked.value(),
		_sendReadStories.value(),
		_sendReadStoriesLocked.value(),
		_sendOnlinePackets.value(),
		_sendOnlinePacketsLocked.value(),
		_sendUploadProgress.value(),
		_sendUploadProgressLocked.value(),
		_sendOfflinePacketAfterOnline.value(),
		_sendOfflinePacketAfterOnlineLocked.value()
	) | rpl::on_next([=](
			bool readMsg,
			bool readMsgLocked,
			bool readStories,
			bool readStoriesLocked,
			bool online,
			bool onlineLocked,
			bool upload,
			bool uploadLocked,
			bool offline,
			bool offlineLocked) {
		_ghostModeActive = (readMsgLocked || !readMsg)
			&& (readStoriesLocked || !readStories)
			&& (onlineLocked || !online)
			&& (uploadLocked || !upload)
			&& (offlineLocked || offline);
	}, lifetime);
}

void GhostModeAccountSettings::setSendReadMessages(bool val) {
	if (_sendReadMessages.current() == val) return;
	_sendReadMessages = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setSendReadStories(bool val) {
	if (_sendReadStories.current() == val) return;
	_sendReadStories = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setSendOnlinePackets(bool val) {
	if (_sendOnlinePackets.current() == val) return;
	_sendOnlinePackets = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setSendUploadProgress(bool val) {
	if (_sendUploadProgress.current() == val) return;
	_sendUploadProgress = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setSendOfflinePacketAfterOnline(bool val) {
	if (_sendOfflinePacketAfterOnline.current() == val) return;
	_sendOfflinePacketAfterOnline = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setMarkReadAfterAction(bool val) {
	if (_markReadAfterAction.current() == val) return;
	_markReadAfterAction = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setUseScheduledMessages(bool val) {
	if (_useScheduledMessages.current() == val) return;
	_useScheduledMessages = val;
	AyuSettings::save();
}

bool GhostModeAccountSettings::shouldSendWithoutSound() const {
	switch (_sendWithoutSound.current()) {
	case SendWithoutSoundOption::Never:
		return false;
	case SendWithoutSoundOption::InGhostMode:
		return isGhostModeActive();
	case SendWithoutSoundOption::Always:
		return true;
	}
	Unexpected("Value in GhostModeAccountSettings::shouldSendWithoutSound.");
}

void GhostModeAccountSettings::setSendWithoutSound(
		SendWithoutSoundOption val) {
	if (_sendWithoutSound.current() == val) return;
	_sendWithoutSound = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setSuggestGhostModeBeforeViewingStory(bool val) {
	if (_suggestGhostModeBeforeViewingStory.current() == val) return;
	_suggestGhostModeBeforeViewingStory = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setGhostModeEnabled(bool val) {
	if (!_sendReadMessagesLocked.current()) _sendReadMessages = !val;
	if (!_sendReadStoriesLocked.current()) _sendReadStories = !val;
	if (!_sendOnlinePacketsLocked.current()) _sendOnlinePackets = !val;
	if (!_sendUploadProgressLocked.current()) _sendUploadProgress = !val;
	if (!_sendOfflinePacketAfterOnlineLocked.current()) _sendOfflinePacketAfterOnline = val;
	AyuSettings::save();

	if (val) {
		if (const auto window = Core::App().activeWindow()) {
			if (const auto session = window->maybeSession()) {
				AyuWorker::markAsOnline(session);
			}
		}
	}
}

void GhostModeAccountSettings::setSendReadMessagesLocked(bool val) {
	if (_sendReadMessagesLocked.current() == val) return;
	_sendReadMessagesLocked = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setSendReadStoriesLocked(bool val) {
	if (_sendReadStoriesLocked.current() == val) return;
	_sendReadStoriesLocked = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setSendOnlinePacketsLocked(bool val) {
	if (_sendOnlinePacketsLocked.current() == val) return;
	_sendOnlinePacketsLocked = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setSendUploadProgressLocked(bool val) {
	if (_sendUploadProgressLocked.current() == val) return;
	_sendUploadProgressLocked = val;
	AyuSettings::save();
}

void GhostModeAccountSettings::setSendOfflinePacketAfterOnlineLocked(bool val) {
	if (_sendOfflinePacketAfterOnlineLocked.current() == val) return;
	_sendOfflinePacketAfterOnlineLocked = val;
	AyuSettings::save();
}

void to_json(nlohmann::json &j, const GhostModeAccountSettings &s) {
	j = nlohmann::json{
		{"sendReadMessages", s._sendReadMessages.current()},
		{"sendReadStories", s._sendReadStories.current()},
		{"sendOnlinePackets", s._sendOnlinePackets.current()},
		{"sendUploadProgress", s._sendUploadProgress.current()},
		{"sendOfflinePacketAfterOnline", s._sendOfflinePacketAfterOnline.current()},
		{"markReadAfterAction", s._markReadAfterAction.current()},
		{"useScheduledMessages", s._useScheduledMessages.current()},
		{"sendWithoutSound", s._sendWithoutSound.current()},
		{"suggestGhostModeBeforeViewingStory", s._suggestGhostModeBeforeViewingStory.current()},
		{"sendReadMessagesLocked", s._sendReadMessagesLocked.current()},
		{"sendReadStoriesLocked", s._sendReadStoriesLocked.current()},
		{"sendOnlinePacketsLocked", s._sendOnlinePacketsLocked.current()},
		{"sendUploadProgressLocked", s._sendUploadProgressLocked.current()},
		{"sendOfflinePacketAfterOnlineLocked", s._sendOfflinePacketAfterOnlineLocked.current()}
	};
}

void from_json(const nlohmann::json &j, GhostModeAccountSettings &s) {
	s._sendReadMessages = ValueOr(j, "sendReadMessages", true);
	s._sendReadStories = ValueOr(j, "sendReadStories", true);
	s._sendOnlinePackets = ValueOr(j, "sendOnlinePackets", true);
	s._sendUploadProgress = ValueOr(j, "sendUploadProgress", true);
	s._sendOfflinePacketAfterOnline = ValueOr(j, "sendOfflinePacketAfterOnline", false);
	s._markReadAfterAction = ValueOr(j, "markReadAfterAction", true);
	s._useScheduledMessages = ValueOr(j, "useScheduledMessages", false);
	const auto sendWithoutSound = j.find("sendWithoutSound");
	s._sendWithoutSound = (sendWithoutSound == j.end())
		? SendWithoutSoundOption::Never
		: sendWithoutSound->is_boolean()
		? (sendWithoutSound->get<bool>()
			? SendWithoutSoundOption::Always
			: SendWithoutSoundOption::Never)
		: sendWithoutSound->get<SendWithoutSoundOption>();
	s._suggestGhostModeBeforeViewingStory = ValueOr(j, "suggestGhostModeBeforeViewingStory", true);
	s._sendReadMessagesLocked = ValueOr(j, "sendReadMessagesLocked", false);
	s._sendReadStoriesLocked = ValueOr(j, "sendReadStoriesLocked", false);
	s._sendOnlinePacketsLocked = ValueOr(j, "sendOnlinePacketsLocked", false);
	s._sendUploadProgressLocked = ValueOr(j, "sendUploadProgressLocked", false);
	s._sendOfflinePacketAfterOnlineLocked = ValueOr(j, "sendOfflinePacketAfterOnlineLocked", false);
}

void MessageShotSettings::setShowBackground(bool val) {
	if (_showBackground.current() == val) return;
	_showBackground = val;
	AyuSettings::save();
}

void MessageShotSettings::setShowDate(bool val) {
	if (_showDate.current() == val) return;
	_showDate = val;
	AyuSettings::save();
}

void MessageShotSettings::setShowReactions(bool val) {
	if (_showReactions.current() == val) return;
	_showReactions = val;
	AyuSettings::save();
}

void MessageShotSettings::setShowHeaderDecorations(bool val) {
	if (_showHeaderDecorations.current() == val) return;
	_showHeaderDecorations = val;
	AyuSettings::save();
}

void MessageShotSettings::setShowColorfulReplies(bool val) {
	if (_showColorfulReplies.current() == val) return;
	_showColorfulReplies = val;
	AyuSettings::save();
}

void MessageShotSettings::setRevealSpoilers(bool val) {
	if (_revealSpoilers.current() == val) return;
	_revealSpoilers = val;
	AyuSettings::save();
}

bool MessageShotSettings::isCloudThemeEmpty() const {
	return !_cloudThemeId.current()
		&& !_cloudThemeAccessHash.current()
		&& !_cloudThemeDocumentId.current()
		&& _cloudThemeTitle.current().isEmpty();
}

void MessageShotSettings::clearCloudThemeData() {
	_cloudThemeId = uint64(0);
	_cloudThemeAccessHash = uint64(0);
	_cloudThemeDocumentId = uint64(0);
	_cloudThemeTitle = QString();
	_cloudThemeAccountId = uint64(0);
}

void MessageShotSettings::setEmbeddedTheme(int type, uint32 accentColor) {
	if (_embeddedThemeType.current() == type
		&& _embeddedThemeAccentColor.current() == accentColor
		&& isCloudThemeEmpty()) {
		return;
	}
	_embeddedThemeType = type;
	_embeddedThemeAccentColor = accentColor;
	clearCloudThemeData();
	AyuSettings::save();
}

void MessageShotSettings::setCloudTheme(
		uint64 accountId,
		uint64 id,
		uint64 accessHash,
		uint64 documentId,
		const QString &title) {
	if (_embeddedThemeType.current() == -1
		&& _embeddedThemeAccentColor.current() == 0
		&& _cloudThemeAccountId.current() == accountId
		&& _cloudThemeId.current() == id
		&& _cloudThemeAccessHash.current() == accessHash
		&& _cloudThemeDocumentId.current() == documentId
		&& _cloudThemeTitle.current() == title) {
		return;
	}
	_embeddedThemeType = -1;
	_embeddedThemeAccentColor = uint32(0);
	_cloudThemeAccountId = accountId;
	_cloudThemeId = id;
	_cloudThemeAccessHash = accessHash;
	_cloudThemeDocumentId = documentId;
	_cloudThemeTitle = title;
	AyuSettings::save();
}

void MessageShotSettings::clearTheme() {
	if (_embeddedThemeType.current() == -1
		&& _embeddedThemeAccentColor.current() == 0
		&& isCloudThemeEmpty()) {
		return;
	}
	_embeddedThemeType = -1;
	_embeddedThemeAccentColor = uint32(0);
	clearCloudThemeData();
	AyuSettings::save();
}

void to_json(nlohmann::json &j, const MessageShotSettings &s) {
	j = nlohmann::json{
		{"showBackground", s._showBackground.current()},
		{"showDate", s._showDate.current()},
		{"showReactions", s._showReactions.current()},
		{"showHeaderDecorations", s._showHeaderDecorations.current()},
		{"showColorfulReplies", s._showColorfulReplies.current()},
		{"revealSpoilers", s._revealSpoilers.current()},
		{"embeddedThemeType", s._embeddedThemeType.current()},
		{"embeddedThemeAccentColor", s._embeddedThemeAccentColor.current()},
		{"cloudThemeId", s._cloudThemeId.current()},
		{"cloudThemeAccessHash", s._cloudThemeAccessHash.current()},
		{"cloudThemeDocumentId", s._cloudThemeDocumentId.current()},
		{"cloudThemeTitle", s._cloudThemeTitle.current()},
		{"cloudThemeAccountId", s._cloudThemeAccountId.current()},
	};
}

void from_json(const nlohmann::json &j, MessageShotSettings &s) {
	s._showBackground = ValueOr(j, "showBackground", true);
	s._showDate = ValueOr(j, "showDate", false);
	s._showReactions = ValueOr(j, "showReactions", false);
	s._showHeaderDecorations = ValueOr(j, "showHeaderDecorations", true);
	s._showColorfulReplies = ValueOr(j, "showColorfulReplies", true);
	s._revealSpoilers = ValueOr(j, "revealSpoilers", true);
	s._embeddedThemeType = ValueOr(j, "embeddedThemeType", ValueOr(j, "themeType", -1));
	s._embeddedThemeAccentColor = ValueOr(j, "embeddedThemeAccentColor", ValueOr(j, "themeAccentColor", uint32(0)));
	s._cloudThemeId = ValueOr(j, "cloudThemeId", uint64(0));
	s._cloudThemeAccessHash = ValueOr(j, "cloudThemeAccessHash", uint64(0));
	s._cloudThemeDocumentId = ValueOr(j, "cloudThemeDocumentId", uint64(0));
	s._cloudThemeTitle = ValueOr(j, "cloudThemeTitle", QString());
	s._cloudThemeAccountId = ValueOr(j, "cloudThemeAccountId", uint64(0));
}

AyuSettings::AyuSettings()
: _appIcon(AyuAssets::DEFAULT_ICON)
, _editedMark(Core::IsAppLaunched()
	? tr::lng_edited(tr::now)
	: u"edited"_q) {
}

AyuSettings &AyuSettings::getInstance() {
	static AyuSettings instance;
	return instance;
}

void AyuSettings::load() {
	auto &settings = getInstance();

	auto p = ReadSettingsJson();
	if (p.is_object()) {
		if (!p.contains("ghostModeSettings")) {
			p["ghostModeSettings"] = nlohmann::json::object({
				{"0", {
					{"sendReadMessages", ValueOr(p, "sendReadMessages", true)},
					{"sendReadStories", ValueOr(p, "sendReadStories", true)},
					{"sendOnlinePackets", ValueOr(p, "sendOnlinePackets", true)},
					{"sendUploadProgress", ValueOr(p, "sendUploadProgress", true)},
					{"sendOfflinePacketAfterOnline", ValueOr(p, "sendOfflinePacketAfterOnline", false)},
					{"markReadAfterAction", ValueOr(p, "markReadAfterAction", true)},
					{"useScheduledMessages", ValueOr(p, "useScheduledMessages", false)},
					{"sendWithoutSound", ValueOr(p, "sendWithoutSound", false)}
				}}
			});
			p["useGlobalGhostMode"] = true;

			LOG(("AyuGramSettings: migrated ghost mode settings to per-account format"));
		}

		try {
			from_json(p, settings);
		} catch (...) {
			LOG(("AyuGramSettings: failed to parse settings file"));
		}
	}

	if (Core::Launcher::Instance().launchRequest().options.ghost) {
		auto &ghost = AyuSettings::ghost();
		ghost._sendReadMessages = false;
		ghost._sendReadStories = false;
		ghost._sendOnlinePackets = false;
		ghost._sendUploadProgress = false;
		ghost._sendOfflinePacketAfterOnline = true;
	}

	settings.validate();
}

void AyuSettings::save() {
	const auto data = json(getInstance()).dump(
		4,
		' ',
		false,
		json::error_handler_t::replace);

	auto file = QSaveFile(SettingsPath());
	if (!file.open(QIODevice::WriteOnly)) {
		LOG(("AyuGramSettings: failed to open settings file for writing"));
		return;
	}
	file.write(data.data(), qint64(data.size()));
	if (!file.commit()) {
		LOG(("AyuGramSettings: failed to write settings file"));
	}
}

void AyuSettings::reset() {
	auto &settings = getInstance();
	auto ghostAccounts = base::take(settings._ghostAccounts);
	settings = AyuSettings();
	for (const auto &[userId, account] : ghostAccounts) {
		from_json(json::object(), *account);
	}
	settings._ghostAccounts = std::move(ghostAccounts);
	save();
}

GhostModeAccountSettings &AyuSettings::ghost(not_null<Main::Session*> session) {
	return ghost(session->userId().bare);
}

GhostModeAccountSettings &AyuSettings::ghost(uint64 userId) {
	auto &settings = getInstance();
	const auto overriddenId = settings.getOverriddenGhostUserId(userId);

	auto it = settings._ghostAccounts.find(overriddenId);
	if (it == settings._ghostAccounts.end()) {
		auto account = std::make_unique<GhostModeAccountSettings>();
		it = settings._ghostAccounts.emplace(overriddenId, std::move(account)).first;
	}

	return *it->second;
}

GhostModeAccountSettings &AyuSettings::ghost() {
	if (const auto window = Core::App().activeWindow()) {
		if (const auto session = window->maybeSession()) {
			return ghost(session);
		}
	}
	return ghost(0);
}

void AyuSettings::setUseGlobalGhostMode(bool val) {
	if (_useGlobalGhostMode.current() == val) return;
	_useGlobalGhostMode = val;
	save();
}

void AyuSettings::addShadowBan(int64 id) {
	if (_shadowBanIds.insert(id).second) {
		FiltersCacheController::rebuildCache();
		FiltersCacheController::fireUpdate();
		save();
	}
}

void AyuSettings::removeShadowBan(int64 id) {
	if (_shadowBanIds.erase(id) > 0) {
		FiltersCacheController::rebuildCache();
		FiltersCacheController::fireUpdate();
		save();
	}
}

void AyuSettings::validate() {
	AyuSettings defaults;
	auto modified = false;

	const auto validateRange = [&](auto &var, auto min, auto max, const auto &defaultVar) {
		if (var.current() < min || var.current() > max) {
			var = defaultVar.current();
			modified = true;
		}
	};

	const auto validateEnum = [&](auto &var, const auto &defaultVar, int max = 2) {
		const auto intVal = static_cast<int>(var.current());
		if (intVal < 0 || intVal > max) {
			var = defaultVar.current();
			modified = true;
		}
	};

	validateEnum(_showPeerId, defaults._showPeerId);
	validateEnum(_channelBottomButton, defaults._channelBottomButton, 3);
	validateEnum(_showReactionsPanelInContextMenu, defaults._showReactionsPanelInContextMenu);
	validateEnum(_showViewsPanelInContextMenu, defaults._showViewsPanelInContextMenu);
	validateEnum(_showHideMessageInContextMenu, defaults._showHideMessageInContextMenu);
	validateEnum(_showUserMessagesInContextMenu, defaults._showUserMessagesInContextMenu);
	validateEnum(_showMessageDetailsInContextMenu, defaults._showMessageDetailsInContextMenu);
	validateEnum(_showRepeatMessageInContextMenu, defaults._showRepeatMessageInContextMenu);
	validateEnum(_showAddFilterInContextMenu, defaults._showAddFilterInContextMenu);

	validateEnum(_translationProvider, defaults._translationProvider, 4);
	if ((_translationProvider.current() == TranslationProvider::Native)
		&& !Platform::IsTranslateProviderAvailable()) {
		_translationProvider = defaults._translationProvider.current();
		modified = true;
	}

	validateRange(_messageBubbleRadius, 0, 16, defaults._messageBubbleRadius);
	validateRange(_wideMultiplier, 0.5, 4.0, defaults._wideMultiplier);
	validateRange(_avatarCorners, 0, AyuUiSettings::kMaxAvatarCorners, defaults._avatarCorners);

	const auto embeddedType = _messageShotSettings._embeddedThemeType.current();
	const auto embeddedTypeValid = (embeddedType == -1) || (embeddedType >= 0 && embeddedType <= 3); // from Window::Theme::EmbeddedType::DayBlue to Window::Theme::EmbeddedType::NightGreen
	if (!embeddedTypeValid) {
		_messageShotSettings._embeddedThemeType = defaults._messageShotSettings._embeddedThemeType.current();
		_messageShotSettings._embeddedThemeAccentColor = defaults._messageShotSettings._embeddedThemeAccentColor.current();
		modified = true;
	}

	if (modified) {
		save();
	}
}

void AyuSettings::setSaveDeletedMessages(bool val) {
	if (_saveDeletedMessages.current() == val) return;
	_saveDeletedMessages = val;
	save();
}

void AyuSettings::setSaveMessagesHistory(bool val) {
	if (_saveMessagesHistory.current() == val) return;
	_saveMessagesHistory = val;
	save();
}

void AyuSettings::setSaveForBots(bool val) {
	if (_saveForBots.current() == val) return;
	_saveForBots = val;
	save();
}

void AyuSettings::setFiltersEnabled(bool val) {
	if (_filtersEnabled.current() == val) return;
	_filtersEnabled = val;
	save();
}

void AyuSettings::setFiltersEnabledInChats(bool val) {
	if (_filtersEnabledInChats.current() == val) return;
	_filtersEnabledInChats = val;
	save();
}

void AyuSettings::setFiltersSkipSharedWhenCanDelete(bool val) {
	if (_filtersSkipSharedWhenCanDelete.current() == val) return;
	_filtersSkipSharedWhenCanDelete = val;
	save();
}

void AyuSettings::setHideFromBlocked(bool val) {
	if (_hideFromBlocked.current() == val) return;
	_hideFromBlocked = val;
	save();
}

void AyuSettings::setSemiTransparentDeletedMessages(bool val) {
	if (_semiTransparentDeletedMessages.current() == val) return;
	_semiTransparentDeletedMessages = val;
	save();
}

void AyuSettings::setDisableAds(bool val) {
	if (_disableAds.current() == val) return;
	_disableAds = val;
	save();
}

void AyuSettings::setDisableStories(bool val) {
	if (_disableStories.current() == val) return;
	_disableStories = val;
	save();
}

void AyuSettings::setDisableCustomBackgrounds(bool val) {
	if (_disableCustomBackgrounds.current() == val) return;
	_disableCustomBackgrounds = val;
	save();
}

void AyuSettings::setHidePremiumStatuses(bool val) {
	if (_hidePremiumStatuses.current() == val) return;
	_hidePremiumStatuses = val;
	save();
}

void AyuSettings::setShowOnlyAddedEmojisAndStickers(bool val) {
	if (_showOnlyAddedEmojisAndStickers.current() == val) return;
	_showOnlyAddedEmojisAndStickers = val;
	save();
}

void AyuSettings::setCollapseSimilarChannels(bool val) {
	if (_collapseSimilarChannels.current() == val) return;
	_collapseSimilarChannels = val;
	save();
}

void AyuSettings::setHideSimilarChannels(bool val) {
	if (_hideSimilarChannels.current() == val) return;
	_hideSimilarChannels = val;
	save();
}

void AyuSettings::setMessageBubbleRadius(int val) {
	if (_messageBubbleRadius.current() == val) return;
	_messageBubbleRadius = val;
	save();
}

void AyuSettings::setWideMultiplier(double val) {
	if (_wideMultiplier.current() == val) return;
	_wideMultiplier = val;
	// doesn't work because it should be set before style::StartManager()
	// AyuUiSettings::setWideMultiplier(val);
	// repaintApp();
	save();
}

void AyuSettings::setSpoofWebviewAsAndroid(bool val) {
	if (_spoofWebviewAsAndroid.current() == val) return;
	_spoofWebviewAsAndroid = val;
	save();
}

void AyuSettings::setDisableOpenLinkWarning(bool val) {
	if (_disableOpenLinkWarning.current() == val) return;
	_disableOpenLinkWarning = val;
	save();
}

void AyuSettings::setIncreaseWebviewHeight(bool val) {
	if (_increaseWebviewHeight.current() == val) return;
	_increaseWebviewHeight = val;
	save();
}

void AyuSettings::setIncreaseWebviewWidth(bool val) {
	if (_increaseWebviewWidth.current() == val) return;
	_increaseWebviewWidth = val;
	save();
}

void AyuSettings::setMaterialSwitches(bool val) {
	if (_materialSwitches.current() == val) return;
	_materialSwitches = val;
	AyuUiSettings::setMaterialSwitches(val);
	RepaintApp();
	save();
}

void AyuSettings::setRemoveMessageTail(bool val) {
	if (_removeMessageTail.current() == val) return;
	_removeMessageTail = val;
	save();
}

void AyuSettings::setShowForwardsCount(bool val) {
	if (_showForwardsCount.current() == val) return;
	_showForwardsCount = val;
	save();
}

void AyuSettings::setDisableNotificationsDelay(bool val) {
	if (_disableNotificationsDelay.current() == val) return;
	_disableNotificationsDelay = val;
	save();
}

void AyuSettings::setLocalPremium(bool val) {
	if (_localPremium.current() == val) return;
	_localPremium = val;
	save();
}

void AyuSettings::setShowChannelReactions(bool val) {
	if (_showChannelReactions.current() == val) return;
	_showChannelReactions = val;
	save();
}

void AyuSettings::setShowGroupReactions(bool val) {
	if (_showGroupReactions.current() == val) return;
	_showGroupReactions = val;
	save();
}

void AyuSettings::setShowPrivateChatReactions(bool val) {
	if (_showPrivateChatReactions.current() == val) return;
	_showPrivateChatReactions = val;
	save();
}

void AyuSettings::setAppIcon(const QString &val) {
	if (_appIcon.current() == val) return;
	_appIcon = val;
	save();
}

void AyuSettings::setSimpleQuotesAndReplies(bool val) {
	if (_simpleQuotesAndReplies.current() == val) return;
	_simpleQuotesAndReplies = val;
	save();
}

void AyuSettings::setHideFastShare(bool val) {
	if (_hideFastShare.current() == val) return;
	_hideFastShare = val;
	save();
}

void AyuSettings::setReplaceBottomInfoWithIcons(bool val) {
	if (_replaceBottomInfoWithIcons.current() == val) return;
	_replaceBottomInfoWithIcons = val;
	save();
}

void AyuSettings::setDeletedMark(const QString &val) {
	if (_deletedMark.current() == val) return;
	_deletedMark = val;
	save();
}

void AyuSettings::setEditedMark(const QString &val) {
	if (_editedMark.current() == val) return;
	_editedMark = val;
	save();
}

void AyuSettings::setUnlimitedRecentStickers(bool val) {
	if (_unlimitedRecentStickers.current() == val) return;
	_unlimitedRecentStickers = val;
	save();
}

void AyuSettings::setShowReactionsPanelInContextMenu(ContextMenuVisibility val) {
	if (_showReactionsPanelInContextMenu.current() == val) return;
	_showReactionsPanelInContextMenu = val;
	save();
}

void AyuSettings::setShowViewsPanelInContextMenu(ContextMenuVisibility val) {
	if (_showViewsPanelInContextMenu.current() == val) return;
	_showViewsPanelInContextMenu = val;
	save();
}

void AyuSettings::setShowHideMessageInContextMenu(ContextMenuVisibility val) {
	if (_showHideMessageInContextMenu.current() == val) return;
	_showHideMessageInContextMenu = val;
	save();
}

void AyuSettings::setShowUserMessagesInContextMenu(ContextMenuVisibility val) {
	if (_showUserMessagesInContextMenu.current() == val) return;
	_showUserMessagesInContextMenu = val;
	save();
}

void AyuSettings::setShowMessageDetailsInContextMenu(ContextMenuVisibility val) {
	if (_showMessageDetailsInContextMenu.current() == val) return;
	_showMessageDetailsInContextMenu = val;
	save();
}

void AyuSettings::setShowRepeatMessageInContextMenu(ContextMenuVisibility val) {
	if (_showRepeatMessageInContextMenu.current() == val) return;
	_showRepeatMessageInContextMenu = val;
	save();
}

void AyuSettings::setShowAddFilterInContextMenu(ContextMenuVisibility val) {
	if (_showAddFilterInContextMenu.current() == val) return;
	_showAddFilterInContextMenu = val;
	save();
}

void AyuSettings::setShowAttachButtonInMessageField(bool val) {
	if (_showAttachButtonInMessageField.current() == val) return;
	_showAttachButtonInMessageField = val;
	save();
}

void AyuSettings::setShowCommandsButtonInMessageField(bool val) {
	if (_showCommandsButtonInMessageField.current() == val) return;
	_showCommandsButtonInMessageField = val;
	save();
}

void AyuSettings::setShowEmojiButtonInMessageField(bool val) {
	if (_showEmojiButtonInMessageField.current() == val) return;
	_showEmojiButtonInMessageField = val;
	save();
}

void AyuSettings::setShowMicrophoneButtonInMessageField(bool val) {
	if (_showMicrophoneButtonInMessageField.current() == val) return;
	_showMicrophoneButtonInMessageField = val;
	save();
}

void AyuSettings::setShowAutoDeleteButtonInMessageField(bool val) {
	if (_showAutoDeleteButtonInMessageField.current() == val) return;
	_showAutoDeleteButtonInMessageField = val;
	save();
}

void AyuSettings::setShowGiftButtonInMessageField(bool val) {
	if (_showGiftButtonInMessageField.current() == val) return;
	_showGiftButtonInMessageField = val;
	save();
}

void AyuSettings::setShowAiEditorButtonInMessageField(bool val) {
	if (_showAiEditorButtonInMessageField.current() == val) return;
	_showAiEditorButtonInMessageField = val;
	save();
}

void AyuSettings::setShowAttachPopup(bool val) {
	if (_showAttachPopup.current() == val) return;
	_showAttachPopup = val;
	save();
}

void AyuSettings::setShowEmojiPopup(bool val) {
	if (_showEmojiPopup.current() == val) return;
	_showEmojiPopup = val;
	save();
}

void AyuSettings::setShowMyProfileInDrawer(bool val) {
	if (_showMyProfileInDrawer.current() == val) return;
	_showMyProfileInDrawer = val;
	save();
}

void AyuSettings::setShowBotsInDrawer(bool val) {
	if (_showBotsInDrawer.current() == val) return;
	_showBotsInDrawer = val;
	save();
}

void AyuSettings::setShowNewGroupInDrawer(bool val) {
	if (_showNewGroupInDrawer.current() == val) return;
	_showNewGroupInDrawer = val;
	save();
}

void AyuSettings::setShowNewChannelInDrawer(bool val) {
	if (_showNewChannelInDrawer.current() == val) return;
	_showNewChannelInDrawer = val;
	save();
}

void AyuSettings::setShowContactsInDrawer(bool val) {
	if (_showContactsInDrawer.current() == val) return;
	_showContactsInDrawer = val;
	save();
}

void AyuSettings::setShowCallsInDrawer(bool val) {
	if (_showCallsInDrawer.current() == val) return;
	_showCallsInDrawer = val;
	save();
}

void AyuSettings::setShowSavedMessagesInDrawer(bool val) {
	if (_showSavedMessagesInDrawer.current() == val) return;
	_showSavedMessagesInDrawer = val;
	save();
}

void AyuSettings::setShowLReadToggleInDrawer(bool val) {
	if (_showLReadToggleInDrawer.current() == val) return;
	_showLReadToggleInDrawer = val;
	save();
}

void AyuSettings::setShowSReadToggleInDrawer(bool val) {
	if (_showSReadToggleInDrawer.current() == val) return;
	_showSReadToggleInDrawer = val;
	save();
}

void AyuSettings::setShowMoneyInDrawer(bool val) {
	if (_showMoneyInDrawer.current() == val) return;
	_showMoneyInDrawer = val;
	save();
}

void AyuSettings::setShowNewsInDrawer(bool val) {
	if (_showNewsInDrawer.current() == val) return;
	_showNewsInDrawer = val;
	save();
}

void AyuSettings::setShowNightModeToggleInDrawer(bool val) {
	if (_showNightModeToggleInDrawer.current() == val) return;
	_showNightModeToggleInDrawer = val;
	save();
}

void AyuSettings::setShowGhostToggleInDrawer(bool val) {
	if (_showGhostToggleInDrawer.current() == val) return;
	_showGhostToggleInDrawer = val;
	save();
}

void AyuSettings::setShowStreamerToggleInDrawer(bool val) {
	if (_showStreamerToggleInDrawer.current() == val) return;
	_showStreamerToggleInDrawer = val;
	save();
}

void AyuSettings::setShowGhostToggleInTray(bool val) {
	if (_showGhostToggleInTray.current() == val) return;
	_showGhostToggleInTray = val;
	save();
}

void AyuSettings::setShowStreamerToggleInTray(bool val) {
	if (_showStreamerToggleInTray.current() == val) return;
	_showStreamerToggleInTray = val;
	save();
}

void AyuSettings::setMonoFont(const QString &val) {
	if (_monoFont.current() == val) return;
	_monoFont = val;
	// doesn't work because `static const auto family = ...`
	// AyuUiSettings::setMonoFont(val);
	// repaintApp();
	save();
}

void AyuSettings::setHideNotificationCounters(bool val) {
	if (_hideNotificationCounters.current() == val) return;
	_hideNotificationCounters = val;
	save();
}

void AyuSettings::setHideNotificationBadge(bool val) {
	if (_hideNotificationBadge.current() == val) return;
	_hideNotificationBadge = val;
	Core::App().refreshApplicationIcon();
	Core::App().tray().updateIconCounters();
	Core::App().domain().notifyUnreadBadgeChanged();
	save();
}

void AyuSettings::setHideAllChatsFolder(bool val) {
	if (_hideAllChatsFolder.current() == val) return;
	_hideAllChatsFolder = val;
	save();
}

void AyuSettings::setChannelBottomButton(ChannelBottomButton val) {
	if (_channelBottomButton.current() == val) return;
	_channelBottomButton = val;
	save();
}

void AyuSettings::setQuickAdminShortcuts(bool val) {
	if (_quickAdminShortcuts.current() == val) return;
	_quickAdminShortcuts = val;
	save();
}

void AyuSettings::setDisableGreetingSticker(bool val) {
	if (_disableGreetingSticker.current() == val) return;
	_disableGreetingSticker = val;
	save();
}

void AyuSettings::setAutoRunWidgets(bool val) {
	if (_autoRunWidgets.current() == val) return;
	_autoRunWidgets = val;
	save();
}

void AyuSettings::setShowPeerId(PeerIdDisplay val) {
	if (_showPeerId.current() == val) return;
	_showPeerId = val;
	save();
}

void AyuSettings::setShowMessageSeconds(bool val) {
	if (_showMessageSeconds.current() == val) return;
	_showMessageSeconds = val;
	save();
}

void AyuSettings::setShowMessageShot(bool val) {
	if (_showMessageShot.current() == val) return;
	_showMessageShot = val;
	save();
}

void AyuSettings::setFilterZalgo(bool val) {
	if (_filterZalgo.current() == val) return;
	_filterZalgo = val;
	save();
}

void AyuSettings::setStickerConfirmation(bool val) {
	if (_stickerConfirmation.current() == val) return;
	_stickerConfirmation = val;
	save();
}

void AyuSettings::setGifConfirmation(bool val) {
	if (_gifConfirmation.current() == val) return;
	_gifConfirmation = val;
	save();
}

void AyuSettings::setVoiceConfirmation(bool val) {
	if (_voiceConfirmation.current() == val) return;
	_voiceConfirmation = val;
	save();
}

void AyuSettings::setRoundConfirmation(bool val) {
	if (_roundConfirmation.current() == val) return;
	_roundConfirmation = val;
	save();
}

void AyuSettings::setTranslationProvider(TranslationProvider val) {
	if ((val == TranslationProvider::Native)
		&& !Platform::IsTranslateProviderAvailable()) {
		val = TranslationProvider::Telegram;
	}
	if (_translationProvider.current() == val) return;
	_translationProvider = val;
	if (const auto manager = Ayu::Translator::TranslateManager::currentInstance()) {
		manager->resetCache();
	}
	save();
}

void AyuSettings::setAdaptiveCoverColor(bool val) {
	if (_adaptiveCoverColor.current() == val) return;
	_adaptiveCoverColor = val;
	save();
}

void AyuSettings::setImproveLinkPreviews(bool val) {
	if (_improveLinkPreviews.current() == val) return;
	_improveLinkPreviews = val;
	save();
}

void AyuSettings::setCrashReporting(bool val) {
	if (_crashReporting.current() == val) return;
	_crashReporting = val;
	save();
}

void AyuSettings::setReduceNetworkActivity(bool val) {
	if (_reduceNetworkActivity.current() == val) return;
	_reduceNetworkActivity = val;
	save();
}

void AyuSettings::setAvatarCorners(int val) {
	if (_avatarCorners.current() == val) return;
	_avatarCorners = val;
	AyuUiSettings::setAvatarCorners(val);
	save();
}

void AyuSettings::setSingleCornerRadius(bool val) {
	if (_singleCornerRadius.current() == val) return;
	_singleCornerRadius = val;
	RepaintApp();
	save();
}

void AyuSettings::setStreamerMode(bool val) {
	if (_streamerMode.current() == val) return;
	_streamerMode = val;
	AyuFeatures::StreamerMode::apply(val);
	save();
}

void to_json(nlohmann::json &j, const AyuSettings &s) {
	auto ghostAccounts = nlohmann::json::object();
	for (const auto &[key, value] : s._ghostAccounts) {
		ghostAccounts[std::to_string(key)] = *value;
	}

	j = nlohmann::json{
		{"ghostModeSettings", ghostAccounts},
		{"useGlobalGhostMode", s._useGlobalGhostMode.current()},
		{"saveDeletedMessages", s._saveDeletedMessages.current()},
		{"saveMessagesHistory", s._saveMessagesHistory.current()},
		{"saveForBots", s._saveForBots.current()},
		{"shadowBanIds", s._shadowBanIds},
		{"filtersEnabled", s._filtersEnabled.current()},
		{"filtersEnabledInChats", s._filtersEnabledInChats.current()},
		{"filtersSkipSharedWhenCanDelete", s._filtersSkipSharedWhenCanDelete.current()},
		{"hideFromBlocked", s._hideFromBlocked.current()},
		{"semiTransparentDeletedMessages", s._semiTransparentDeletedMessages.current()},
		{"disableAds", s._disableAds.current()},
		{"disableStories", s._disableStories.current()},
		{"disableCustomBackgrounds", s._disableCustomBackgrounds.current()},
		{"hidePremiumStatuses", s._hidePremiumStatuses.current()},
		{"showOnlyAddedEmojisAndStickers", s._showOnlyAddedEmojisAndStickers.current()},
		{"collapseSimilarChannels", s._collapseSimilarChannels.current()},
		{"hideSimilarChannels", s._hideSimilarChannels.current()},
		{"messageBubbleRadius", s._messageBubbleRadius.current()},
		{"disableOpenLinkWarning", s._disableOpenLinkWarning.current()},
		{"wideMultiplier", s._wideMultiplier.current()},
		{"spoofWebviewAsAndroid", s._spoofWebviewAsAndroid.current()},
		{"increaseWebviewHeight", s._increaseWebviewHeight.current()},
		{"increaseWebviewWidth", s._increaseWebviewWidth.current()},
		{"materialSwitches", s._materialSwitches.current()},
		{"removeMessageTail", s._removeMessageTail.current()},
		{"showForwardsCount", s._showForwardsCount.current()},
		{"disableNotificationsDelay", s._disableNotificationsDelay.current()},
		{"localPremium", s._localPremium.current()},
		{"showChannelReactions", s._showChannelReactions.current()},
		{"showGroupReactions", s._showGroupReactions.current()},
		{"showPrivateChatReactions", s._showPrivateChatReactions.current()},
		{"appIcon", s._appIcon.current()},
		{"simpleQuotesAndReplies", s._simpleQuotesAndReplies.current()},
		{"hideFastShare", s._hideFastShare.current()},
		{"replaceBottomInfoWithIcons", s._replaceBottomInfoWithIcons.current()},
		{"deletedMark", s._deletedMark.current()},
		{"editedMark", s._editedMark.current()},
		{"unlimitedRecentStickers", s._unlimitedRecentStickers.current()},
		{"showReactionsPanelInContextMenu", s._showReactionsPanelInContextMenu.current()},
		{"showViewsPanelInContextMenu", s._showViewsPanelInContextMenu.current()},
		{"showHideMessageInContextMenu", s._showHideMessageInContextMenu.current()},
		{"showUserMessagesInContextMenu", s._showUserMessagesInContextMenu.current()},
		{"showMessageDetailsInContextMenu", s._showMessageDetailsInContextMenu.current()},
		{"showRepeatMessageInContextMenu", s._showRepeatMessageInContextMenu.current()},
		{"showAddFilterInContextMenu", s._showAddFilterInContextMenu.current()},
		{"showAttachButtonInMessageField", s._showAttachButtonInMessageField.current()},
		{"showCommandsButtonInMessageField", s._showCommandsButtonInMessageField.current()},
		{"showEmojiButtonInMessageField", s._showEmojiButtonInMessageField.current()},
		{"showMicrophoneButtonInMessageField", s._showMicrophoneButtonInMessageField.current()},
		{"showAutoDeleteButtonInMessageField", s._showAutoDeleteButtonInMessageField.current()},
		{"showGiftButtonInMessageField", s._showGiftButtonInMessageField.current()},
		{"showAiEditorButtonInMessageField", s._showAiEditorButtonInMessageField.current()},
		{"showAttachPopup", s._showAttachPopup.current()},
		{"showEmojiPopup", s._showEmojiPopup.current()},
		{"showMyProfileInDrawer", s._showMyProfileInDrawer.current()},
		{"showBotsInDrawer", s._showBotsInDrawer.current()},
		{"showNewGroupInDrawer", s._showNewGroupInDrawer.current()},
		{"showNewChannelInDrawer", s._showNewChannelInDrawer.current()},
		{"showContactsInDrawer", s._showContactsInDrawer.current()},
		{"showCallsInDrawer", s._showCallsInDrawer.current()},
		{"showSavedMessagesInDrawer", s._showSavedMessagesInDrawer.current()},
		{"showLReadToggleInDrawer", s._showLReadToggleInDrawer.current()},
		{"showSReadToggleInDrawer", s._showSReadToggleInDrawer.current()},
		{"showMoneyInDrawer", s._showMoneyInDrawer.current()},
		{"showNewsInDrawer", s._showNewsInDrawer.current()},
		{"showNightModeToggleInDrawer", s._showNightModeToggleInDrawer.current()},
		{"showGhostToggleInDrawer", s._showGhostToggleInDrawer.current()},
		{"showStreamerToggleInDrawer", s._showStreamerToggleInDrawer.current()},
		{"showGhostToggleInTray", s._showGhostToggleInTray.current()},
		{"showStreamerToggleInTray", s._showStreamerToggleInTray.current()},
		{"monoFont", s._monoFont.current()},
		{"hideNotificationCounters", s._hideNotificationCounters.current()},
		{"hideNotificationBadge", s._hideNotificationBadge.current()},
		{"hideAllChatsFolder", s._hideAllChatsFolder.current()},
		{"channelBottomButton", s._channelBottomButton.current()},
		{"quickAdminShortcuts", s._quickAdminShortcuts.current()},
		{"disableGreetingSticker", s._disableGreetingSticker.current()},
		{"autoRunWidgets", s._autoRunWidgets.current()},
		{"showPeerId", s._showPeerId.current()},
		{"showMessageSeconds", s._showMessageSeconds.current()},
		{"showMessageShot", s._showMessageShot.current()},
		{"filterZalgo", s._filterZalgo.current()},
		{"stickerConfirmation", s._stickerConfirmation.current()},
		{"gifConfirmation", s._gifConfirmation.current()},
		{"voiceConfirmation", s._voiceConfirmation.current()},
		{"roundConfirmation", s._roundConfirmation.current()},
		{"translationProvider", s._translationProvider.current()},
		{"adaptiveCoverColor", s._adaptiveCoverColor.current()},
		{"improveLinkPreviews", s._improveLinkPreviews.current()},
		{"crashReporting", s._crashReporting.current()},
		{"reduceNetworkActivity", s._reduceNetworkActivity.current()},
		{"avatarCorners", s._avatarCorners.current()},
		{"singleCornerRadius", s._singleCornerRadius.current()},
		{"streamerMode", s._streamerMode.current()},
		{"unreadIndicatorsDisabled", gUnreadIndicatorsDisabled},
		{"archiveUnreadIndicatorsDisabled", gArchiveUnreadIndicatorsDisabled},
		{"twitterFixupxIv", gTwitterFixupxIv},
		{"fxEmbedTwitterDomain", gFxEmbedTwitterDomain},
		{"fxEmbedBlueskyIv", gFxEmbedBlueskyIv},
		{"fxEmbedBlueskyDomain", gFxEmbedBlueskyDomain},
		{"fxEmbedTranslateLang", gFxEmbedTranslateLang},
		{"fxEmbedResolveTco", gFxEmbedResolveTco},
		{"collapseTopBarActions", gCollapseTopBarActions},
		{"composeBarCustomLayout", gComposeBarCustomLayout},
		{"composeBarHideSendWhenEmpty", gComposeBarHideSendWhenEmpty},
		{"composeBarSendAsInSendSlot", gComposeBarSendAsInSendSlot},
		{"composeBarOrder", gComposeBarOrder},
		{"customFontFiles", gCustomFontFiles},
		{"customFontFileWeights", gCustomFontFileWeights},
		{"customFontFileRoles", gCustomFontFileRoles},
		{"customFontFileSyntheticBold", gCustomFontFileSyntheticBold},
		{"githubAutoCheckUpdates", gGithubAutoCheckUpdates},
		{"githubUpdateIgnoredTag", gGithubUpdateIgnoredTag},
		{"githubUpdateEtag", gGithubUpdateEtag},
		{"messageShotSettings", s._messageShotSettings}
	};
}

void from_json(const nlohmann::json &j, AyuSettings &s) {
	AyuSettings defaults;

	const auto ghostModeSettings = j.find("ghostModeSettings");
	if (ghostModeSettings != j.end() && ghostModeSettings->is_object()) {
		for (const auto &[key, value] : ghostModeSettings->items()) {
			auto ok = false;
			const auto userId = QString::fromStdString(key).toULongLong(&ok);
			if (!ok) {
				continue;
			}
			auto &account = s._ghostAccounts[userId];
			if (!account) {
				account = std::make_unique<GhostModeAccountSettings>();
			}
			from_json(value, *account);
		}
	}

	s._useGlobalGhostMode = ValueOr(j, "useGlobalGhostMode", defaults._useGlobalGhostMode.current());
	s._saveDeletedMessages = ValueOr(j, "saveDeletedMessages", defaults._saveDeletedMessages.current());
	s._saveMessagesHistory = ValueOr(j, "saveMessagesHistory", defaults._saveMessagesHistory.current());
	s._saveForBots = ValueOr(j, "saveForBots", defaults._saveForBots.current());
	s._shadowBanIds = ValueOr(j, "shadowBanIds", defaults._shadowBanIds);
	s._filtersEnabled = ValueOr(j, "filtersEnabled", defaults._filtersEnabled.current());
	s._filtersEnabledInChats = ValueOr(j, "filtersEnabledInChats", defaults._filtersEnabledInChats.current());
	s._filtersSkipSharedWhenCanDelete = ValueOr(j, "filtersSkipSharedWhenCanDelete", defaults._filtersSkipSharedWhenCanDelete.current());
	s._hideFromBlocked = ValueOr(j, "hideFromBlocked", defaults._hideFromBlocked.current());
	s._semiTransparentDeletedMessages = ValueOr(j, "semiTransparentDeletedMessages", defaults._semiTransparentDeletedMessages.current());
	s._disableAds = ValueOr(j, "disableAds", defaults._disableAds.current());
	s._disableStories = ValueOr(j, "disableStories", defaults._disableStories.current());
	s._disableCustomBackgrounds = ValueOr(j, "disableCustomBackgrounds", defaults._disableCustomBackgrounds.current());
	s._hidePremiumStatuses = ValueOr(j, "hidePremiumStatuses", defaults._hidePremiumStatuses.current());
	s._showOnlyAddedEmojisAndStickers = ValueOr(j, "showOnlyAddedEmojisAndStickers", defaults._showOnlyAddedEmojisAndStickers.current());
	s._collapseSimilarChannels = ValueOr(j, "collapseSimilarChannels", defaults._collapseSimilarChannels.current());
	s._hideSimilarChannels = ValueOr(j, "hideSimilarChannels", defaults._hideSimilarChannels.current());
	s._messageBubbleRadius = ValueOr(j, "messageBubbleRadius", defaults._messageBubbleRadius.current());
	s._disableOpenLinkWarning = ValueOr(j, "disableOpenLinkWarning", defaults._disableOpenLinkWarning.current());
	s._wideMultiplier = ValueOr(j, "wideMultiplier", defaults._wideMultiplier.current());
	s._spoofWebviewAsAndroid = ValueOr(j, "spoofWebviewAsAndroid", defaults._spoofWebviewAsAndroid.current());
	s._increaseWebviewHeight = ValueOr(j, "increaseWebviewHeight", defaults._increaseWebviewHeight.current());
	s._increaseWebviewWidth = ValueOr(j, "increaseWebviewWidth", defaults._increaseWebviewWidth.current());
	s._materialSwitches = ValueOr(j, "materialSwitches", defaults._materialSwitches.current());
	s._removeMessageTail = ValueOr(j, "removeMessageTail", defaults._removeMessageTail.current());
	s._showForwardsCount = ValueOr(j, "showForwardsCount", defaults._showForwardsCount.current());
	s._disableNotificationsDelay = ValueOr(j, "disableNotificationsDelay", defaults._disableNotificationsDelay.current());
	s._localPremium = ValueOr(j, "localPremium", defaults._localPremium.current());
	s._showChannelReactions = ValueOr(j, "showChannelReactions", defaults._showChannelReactions.current());
	s._showGroupReactions = ValueOr(j, "showGroupReactions", defaults._showGroupReactions.current());
	s._showPrivateChatReactions = ValueOr(j, "showPrivateChatReactions", defaults._showPrivateChatReactions.current());
	s._appIcon = ValueOr(j, "appIcon", defaults._appIcon.current());
	s._simpleQuotesAndReplies = ValueOr(j, "simpleQuotesAndReplies", defaults._simpleQuotesAndReplies.current());
	s._hideFastShare = ValueOr(j, "hideFastShare", defaults._hideFastShare.current());
	s._replaceBottomInfoWithIcons = ValueOr(j, "replaceBottomInfoWithIcons", defaults._replaceBottomInfoWithIcons.current());
	s._deletedMark = ValueOr(j, "deletedMark", defaults._deletedMark.current());
	s._editedMark = ValueOr(j, "editedMark", defaults._editedMark.current());
	s._unlimitedRecentStickers = ValueOr(j, "unlimitedRecentStickers", defaults._unlimitedRecentStickers.current());
	s._showReactionsPanelInContextMenu = ValueOr(j, "showReactionsPanelInContextMenu", defaults._showReactionsPanelInContextMenu.current());
	s._showViewsPanelInContextMenu = ValueOr(j, "showViewsPanelInContextMenu", defaults._showViewsPanelInContextMenu.current());
	s._showHideMessageInContextMenu = ValueOr(j, "showHideMessageInContextMenu", defaults._showHideMessageInContextMenu.current());
	s._showUserMessagesInContextMenu = ValueOr(j, "showUserMessagesInContextMenu", defaults._showUserMessagesInContextMenu.current());
	s._showMessageDetailsInContextMenu = ValueOr(j, "showMessageDetailsInContextMenu", defaults._showMessageDetailsInContextMenu.current());
	s._showRepeatMessageInContextMenu = ValueOr(j, "showRepeatMessageInContextMenu", defaults._showRepeatMessageInContextMenu.current());
	s._showAddFilterInContextMenu = ValueOr(j, "showAddFilterInContextMenu", defaults._showAddFilterInContextMenu.current());
	s._showAttachButtonInMessageField = ValueOr(j, "showAttachButtonInMessageField", defaults._showAttachButtonInMessageField.current());
	s._showCommandsButtonInMessageField = ValueOr(j, "showCommandsButtonInMessageField", defaults._showCommandsButtonInMessageField.current());
	s._showEmojiButtonInMessageField = ValueOr(j, "showEmojiButtonInMessageField", defaults._showEmojiButtonInMessageField.current());
	s._showMicrophoneButtonInMessageField = ValueOr(j, "showMicrophoneButtonInMessageField", defaults._showMicrophoneButtonInMessageField.current());
	s._showAutoDeleteButtonInMessageField = ValueOr(j, "showAutoDeleteButtonInMessageField", defaults._showAutoDeleteButtonInMessageField.current());
	s._showGiftButtonInMessageField = ValueOr(j, "showGiftButtonInMessageField", defaults._showGiftButtonInMessageField.current());
	s._showAiEditorButtonInMessageField = ValueOr(j, "showAiEditorButtonInMessageField", defaults._showAiEditorButtonInMessageField.current());
	s._showAttachPopup = ValueOr(j, "showAttachPopup", defaults._showAttachPopup.current());
	s._showEmojiPopup = ValueOr(j, "showEmojiPopup", defaults._showEmojiPopup.current());
	s._showMyProfileInDrawer = ValueOr(j, "showMyProfileInDrawer", defaults._showMyProfileInDrawer.current());
	s._showBotsInDrawer = ValueOr(j, "showBotsInDrawer", defaults._showBotsInDrawer.current());
	s._showNewGroupInDrawer = ValueOr(j, "showNewGroupInDrawer", defaults._showNewGroupInDrawer.current());
	s._showNewChannelInDrawer = ValueOr(j, "showNewChannelInDrawer", defaults._showNewChannelInDrawer.current());
	s._showContactsInDrawer = ValueOr(j, "showContactsInDrawer", defaults._showContactsInDrawer.current());
	s._showCallsInDrawer = ValueOr(j, "showCallsInDrawer", defaults._showCallsInDrawer.current());
	s._showSavedMessagesInDrawer = ValueOr(j, "showSavedMessagesInDrawer", defaults._showSavedMessagesInDrawer.current());
	s._showLReadToggleInDrawer = ValueOr(j, "showLReadToggleInDrawer", defaults._showLReadToggleInDrawer.current());
	s._showSReadToggleInDrawer = ValueOr(j, "showSReadToggleInDrawer", defaults._showSReadToggleInDrawer.current());
	s._showMoneyInDrawer = ValueOr(j, "showMoneyInDrawer", defaults._showMoneyInDrawer.current());
	s._showNewsInDrawer = ValueOr(j, "showNewsInDrawer", defaults._showNewsInDrawer.current());
	s._showNightModeToggleInDrawer = ValueOr(j, "showNightModeToggleInDrawer", defaults._showNightModeToggleInDrawer.current());
	s._showGhostToggleInDrawer = ValueOr(j, "showGhostToggleInDrawer", defaults._showGhostToggleInDrawer.current());
	s._showStreamerToggleInDrawer = ValueOr(j, "showStreamerToggleInDrawer", defaults._showStreamerToggleInDrawer.current());
	s._showGhostToggleInTray = ValueOr(j, "showGhostToggleInTray", defaults._showGhostToggleInTray.current());
	s._showStreamerToggleInTray = ValueOr(j, "showStreamerToggleInTray", defaults._showStreamerToggleInTray.current());
	s._monoFont = ValueOr(j, "monoFont", defaults._monoFont.current());
	s._hideNotificationCounters = ValueOr(j, "hideNotificationCounters", defaults._hideNotificationCounters.current());
	s._hideNotificationBadge = ValueOr(j, "hideNotificationBadge", defaults._hideNotificationBadge.current());
	s._hideAllChatsFolder = ValueOr(j, "hideAllChatsFolder", defaults._hideAllChatsFolder.current());
	s._channelBottomButton = ValueOr(j, "channelBottomButton", defaults._channelBottomButton.current());
	s._quickAdminShortcuts = ValueOr(j, "quickAdminShortcuts", defaults._quickAdminShortcuts.current());
	s._disableGreetingSticker = ValueOr(j, "disableGreetingSticker", defaults._disableGreetingSticker.current());
	s._autoRunWidgets = ValueOr(j, "autoRunWidgets", defaults._autoRunWidgets.current());
	s._showPeerId = ValueOr(j, "showPeerId", defaults._showPeerId.current());
	s._showMessageSeconds = ValueOr(j, "showMessageSeconds", defaults._showMessageSeconds.current());
	s._showMessageShot = ValueOr(j, "showMessageShot", defaults._showMessageShot.current());
	s._filterZalgo = ValueOr(j, "filterZalgo", defaults._filterZalgo.current());
	s._stickerConfirmation = ValueOr(j, "stickerConfirmation", defaults._stickerConfirmation.current());
	s._gifConfirmation = ValueOr(j, "gifConfirmation", defaults._gifConfirmation.current());
	s._voiceConfirmation = ValueOr(j, "voiceConfirmation", defaults._voiceConfirmation.current());
	s._roundConfirmation = ValueOr(j, "roundConfirmation", defaults._roundConfirmation.current());
	s._translationProvider = ValueOr(j, "translationProvider", defaults._translationProvider.current());
	s._adaptiveCoverColor = ValueOr(j, "adaptiveCoverColor", defaults._adaptiveCoverColor.current());
	s._improveLinkPreviews = ValueOr(j, "improveLinkPreviews", defaults._improveLinkPreviews.current());
	s._crashReporting = ValueOr(j, "crashReporting", defaults._crashReporting.current());
	s._reduceNetworkActivity = ValueOr(j, "reduceNetworkActivity", defaults._reduceNetworkActivity.current());
	s._avatarCorners = ValueOr(j, "avatarCorners", defaults._avatarCorners.current());
	s._singleCornerRadius = ValueOr(j, "singleCornerRadius", defaults._singleCornerRadius.current());
	s._streamerMode = ValueOr(j, "streamerMode", defaults._streamerMode.current());
	gUnreadIndicatorsDisabled = ValueOr(j, "unreadIndicatorsDisabled", std::set<uint64>{});
	gArchiveUnreadIndicatorsDisabled = ValueOr(j, "archiveUnreadIndicatorsDisabled", std::set<uint64>{});
	gTwitterFixupxIv = ValueOr(j, "twitterFixupxIv", true);
	gFxEmbedTwitterDomain = ValueOr(j, "fxEmbedTwitterDomain", u"i.fixupx.com"_q);
	gFxEmbedBlueskyIv = ValueOr(j, "fxEmbedBlueskyIv", true);
	gFxEmbedBlueskyDomain = ValueOr(j, "fxEmbedBlueskyDomain", u"i.fxbsky.app"_q);
	gFxEmbedTranslateLang = ValueOr(j, "fxEmbedTranslateLang", QString());
	gFxEmbedResolveTco = ValueOr(j, "fxEmbedResolveTco", true);
	gCollapseTopBarActions = ValueOr(j, "collapseTopBarActions", false);
	gComposeBarCustomLayout = ValueOr(j, "composeBarCustomLayout", false);
	gComposeBarHideSendWhenEmpty = ValueOr(j, "composeBarHideSendWhenEmpty", true);
	gComposeBarSendAsInSendSlot = ValueOr(j, "composeBarSendAsInSendSlot", false);
	gComposeBarOrder = ValueOr(j, "composeBarOrder", std::vector<QString>{});
	gCustomFontFiles = ValueOr(j, "customFontFiles", std::vector<QString>{});
	gCustomFontFileWeights = ValueOr(
		j,
		"customFontFileWeights",
		std::map<std::string, std::vector<int>>{});
	gCustomFontFileRoles = ValueOr(
		j,
		"customFontFileRoles",
		std::map<std::string, int>{});
	gCustomFontFileSyntheticBold = ValueOr(
		j,
		"customFontFileSyntheticBold",
		std::map<std::string, bool>{});
	gGithubAutoCheckUpdates = ValueOr(j, "githubAutoCheckUpdates", true);
	gGithubUpdateIgnoredTag = ValueOr(j, "githubUpdateIgnoredTag", QString());
	gGithubUpdateEtag = ValueOr(j, "githubUpdateEtag", QString());

	const auto messageShotSettings = j.find("messageShotSettings");
	if (messageShotSettings != j.end() && messageShotSettings->is_object()) {
		from_json(*messageShotSettings, s._messageShotSettings);
	}
}

namespace AyuUnreadIndicators {

bool IsDisabled(uint64 userId) {
	return gUnreadIndicatorsDisabled.contains(userId);
}

void SetDisabled(uint64 userId, bool disabled) {
	const auto changed = disabled
		? gUnreadIndicatorsDisabled.insert(userId).second
		: (gUnreadIndicatorsDisabled.erase(userId) > 0);
	if (changed) {
		AyuSettings::save();
	}
}

bool IsArchiveDisabled(uint64 userId) {
	return gArchiveUnreadIndicatorsDisabled.contains(userId);
}

void SetArchiveDisabled(uint64 userId, bool disabled) {
	const auto changed = disabled
		? gArchiveUnreadIndicatorsDisabled.insert(userId).second
		: (gArchiveUnreadIndicatorsDisabled.erase(userId) > 0);
	if (changed) {
		AyuSettings::save();
		gArchiveUnreadIndicatorsUpdates.fire({});
	}
}

rpl::producer<> ArchiveUpdates() {
	return gArchiveUnreadIndicatorsUpdates.events();
}

} // namespace AyuUnreadIndicators

namespace AyuModSettings {

namespace {

QString NormalizeFxEmbedDomain(const QString &raw, const QString &fallback) {
	auto cleaned = raw.trimmed().toLower();
	if (cleaned.isEmpty()) {
		return fallback;
	}
	if (cleaned.startsWith(u"https://"_q)) {
		cleaned = cleaned.mid(8);
	} else if (cleaned.startsWith(u"http://"_q)) {
		cleaned = cleaned.mid(7);
	}
	const auto slash = cleaned.indexOf(u'/');
	if (slash >= 0) {
		cleaned = cleaned.left(slash);
	}
	while (cleaned.endsWith(u'.')) {
		cleaned.chop(1);
	}
	return cleaned.isEmpty() ? fallback : cleaned;
}

QString NormalizeTranslateLang(const QString &raw) {
	auto cleaned = raw.trimmed().toLower();
	if (cleaned.size() != 2
		|| !cleaned[0].isLetter()
		|| !cleaned[1].isLetter()) {
		return QString();
	}
	return cleaned;
}

} // namespace

bool TwitterFixupxIv() {
	return gTwitterFixupxIv;
}

void SetTwitterFixupxIv(bool enabled) {
	if (gTwitterFixupxIv == enabled) {
		return;
	}
	gTwitterFixupxIv = enabled;
	AyuSettings::save();
	gFxEmbedSettingsUpdates.fire({});
}

QString FxEmbedTwitterDomain() {
	return NormalizeFxEmbedDomain(gFxEmbedTwitterDomain, u"i.fixupx.com"_q);
}

void SetFxEmbedTwitterDomain(const QString &domain) {
	const auto normalized = NormalizeFxEmbedDomain(domain, u"i.fixupx.com"_q);
	if (gFxEmbedTwitterDomain == normalized) {
		return;
	}
	gFxEmbedTwitterDomain = normalized;
	AyuSettings::save();
	gFxEmbedSettingsUpdates.fire({});
}

bool FxEmbedBlueskyIv() {
	return gFxEmbedBlueskyIv;
}

void SetFxEmbedBlueskyIv(bool enabled) {
	if (gFxEmbedBlueskyIv == enabled) {
		return;
	}
	gFxEmbedBlueskyIv = enabled;
	AyuSettings::save();
	gFxEmbedSettingsUpdates.fire({});
}

QString FxEmbedBlueskyDomain() {
	return NormalizeFxEmbedDomain(gFxEmbedBlueskyDomain, u"i.fxbsky.app"_q);
}

void SetFxEmbedBlueskyDomain(const QString &domain) {
	const auto normalized = NormalizeFxEmbedDomain(domain, u"i.fxbsky.app"_q);
	if (gFxEmbedBlueskyDomain == normalized) {
		return;
	}
	gFxEmbedBlueskyDomain = normalized;
	AyuSettings::save();
	gFxEmbedSettingsUpdates.fire({});
}

QString FxEmbedTranslateLang() {
	return NormalizeTranslateLang(gFxEmbedTranslateLang);
}

void SetFxEmbedTranslateLang(const QString &lang) {
	const auto normalized = NormalizeTranslateLang(lang);
	if (gFxEmbedTranslateLang == normalized) {
		return;
	}
	gFxEmbedTranslateLang = normalized;
	AyuSettings::save();
	gFxEmbedSettingsUpdates.fire({});
}

bool FxEmbedResolveTco() {
	return gFxEmbedResolveTco;
}

void SetFxEmbedResolveTco(bool enabled) {
	if (gFxEmbedResolveTco == enabled) {
		return;
	}
	gFxEmbedResolveTco = enabled;
	AyuSettings::save();
	gFxEmbedSettingsUpdates.fire({});
}

rpl::producer<> FxEmbedSettingsChanges() {
	return gFxEmbedSettingsUpdates.events();
}

bool CollapseTopBarActions() {
	return gCollapseTopBarActions;
}

void SetCollapseTopBarActions(bool enabled) {
	if (gCollapseTopBarActions == enabled) {
		return;
	}
	gCollapseTopBarActions = enabled;
	AyuSettings::save();
	gCollapseTopBarActionsUpdates.fire_copy(enabled);
}

rpl::producer<bool> CollapseTopBarActionsChanges() {
	return gCollapseTopBarActionsUpdates.events();
}

namespace {

std::vector<QString> DefaultComposeBarOrder() {
	return {
		u"attach"_q,
		u"send_as"_q,
		u"__field__"_q,
		u"ttl"_q,
		u"scheduled"_q,
		u"gift"_q,
		u"silent"_q,
		u"commands"_q,
		u"emoji"_q,
		u"send"_q,
		u"voice"_q,
		u"__hidden__"_q,
	};
}

std::vector<QString> NormalizeComposeBarOrder(const std::vector<QString> &raw) {
	const auto defaults = DefaultComposeBarOrder();
	auto out = std::vector<QString>();
	out.reserve(defaults.size());
	for (const auto &id : raw) {
		if (ranges::contains(defaults, id) && !ranges::contains(out, id)) {
			out.push_back(id);
		}
	}
	for (const auto &id : defaults) {
		if (!ranges::contains(out, id)) {
			if (id == u"__field__"_q) {
				out.insert(out.begin(), id);
			} else if (id == u"__hidden__"_q) {
				out.push_back(id);
			} else {
				const auto hiddenIt = ranges::find(out, u"__hidden__"_q);
				out.insert(hiddenIt, id);
			}
		}
	}
	const auto fieldIt = ranges::find(out, u"__field__"_q);
	const auto hiddenIt = ranges::find(out, u"__hidden__"_q);
	if (fieldIt != out.end() && hiddenIt != out.end() && hiddenIt < fieldIt) {
		std::iter_swap(fieldIt, hiddenIt);
	}
	return out;
}

} // namespace

bool ComposeBarCustomLayout() {
	return gComposeBarCustomLayout;
}

void SetComposeBarCustomLayout(bool enabled) {
	if (gComposeBarCustomLayout == enabled) {
		return;
	}
	gComposeBarCustomLayout = enabled;
	AyuSettings::save();
	gComposeBarLayoutUpdates.fire({});
}

bool ComposeBarHideSendWhenEmpty() {
	return gComposeBarHideSendWhenEmpty;
}

void SetComposeBarHideSendWhenEmpty(bool enabled) {
	if (gComposeBarHideSendWhenEmpty == enabled) {
		return;
	}
	gComposeBarHideSendWhenEmpty = enabled;
	AyuSettings::save();
	gComposeBarLayoutUpdates.fire({});
}

bool ComposeBarSendAsInSendSlot() {
	return gComposeBarSendAsInSendSlot;
}

void SetComposeBarSendAsInSendSlot(bool enabled) {
	if (gComposeBarSendAsInSendSlot == enabled) {
		return;
	}
	gComposeBarSendAsInSendSlot = enabled;
	AyuSettings::save();
	gComposeBarLayoutUpdates.fire({});
}

std::vector<QString> ComposeBarOrder() {
	return NormalizeComposeBarOrder(gComposeBarOrder);
}

void SetComposeBarOrder(std::vector<QString> order) {
	const auto normalized = NormalizeComposeBarOrder(order);
	if (gComposeBarOrder == normalized) {
		return;
	}
	gComposeBarOrder = normalized;
	AyuSettings::save();
	gComposeBarLayoutUpdates.fire({});
}

void ResetComposeBarOrder() {
	SetComposeBarOrder(DefaultComposeBarOrder());
}

rpl::producer<> ComposeBarLayoutChanges() {
	return gComposeBarLayoutUpdates.events();
}

std::vector<QString> CustomFontFiles() {
	return gCustomFontFiles;
}

void SetCustomFontFiles(std::vector<QString> files) {
	if (gCustomFontFiles == files) {
		return;
	}
	gCustomFontFiles = std::move(files);
	AyuSettings::save();
	gCustomFontFilesUpdates.fire({});
}

rpl::producer<> CustomFontFilesChanges() {
	return gCustomFontFilesUpdates.events();
}

QString ApplyCustomFontFiles() {
	if (gCustomFontFiles.empty()) {
		return QString();
	}
	auto regEntries = std::vector<QString>();
	auto boldEntries = std::vector<QString>();
	for (const auto &path : gCustomFontFiles) {
		const auto role = path.startsWith(u"builtin:"_q)
			? CustomFontRole::Both
			: CustomFontFileRole(path);
		if (role == CustomFontRole::Both || role == CustomFontRole::RegularOnly) {
			regEntries.push_back(path);
		}
		if (role == CustomFontRole::Both || role == CustomFontRole::BoldOnly) {
			boldEntries.push_back(path);
		}
	}

	const auto loadRawFont = [](const QString &path) -> QByteArray {
		auto file = QFile(path);
		if (!file.open(QIODevice::ReadOnly)) {
			LOG(("Font Error: could not open custom font '%1'.").arg(path));
			return QByteArray();
		}
		auto data = file.readAll();
		if (data.isEmpty()) {
			LOG(("Font Error: custom font '%1' is empty.").arg(path));
			return QByteArray();
		}
		const auto [regW, bldW] = CustomFontFileWeight(path);
		if (regW > 0 || bldW > 0) {
			PatchVariableFontWeight(data, regW, bldW);
		}
		return data;
	};

	auto families = QStringList();
	const auto pushUnique = [&](const QString &family) {
		if (!family.isEmpty() && !families.contains(family)) {
			families.push_back(family);
		}
	};

	const auto slotCount = std::max(regEntries.size(), boldEntries.size());
	for (size_t slot = 0; slot < slotCount; ++slot) {
		const auto reg = (slot < regEntries.size()) ? regEntries[slot] : QString();
		const auto bld = (slot < boldEntries.size()) ? boldEntries[slot] : QString();
		const auto slotFamily = u"AyuModFont_%1"_q.arg(slot);

		if (reg == bld) {
			if (reg.isEmpty()) {
				continue;
			}
			if (reg.startsWith(u"builtin:"_q)) {
				pushUnique(reg.mid(8).trimmed());
				continue;
			}
			auto data = loadRawFont(reg);
			if (data.isEmpty()) {
				continue;
			}
			if (CustomFontFileSyntheticBold(reg)) {
				PatchStaticFontStyle(data, slotFamily, false);
			}
			const auto id = QFontDatabase::addApplicationFontFromData(data);
			if (id < 0) {
				LOG(("Font Error: could not add custom font '%1'.").arg(reg));
				continue;
			}
			const auto loaded = QFontDatabase::applicationFontFamilies(id);
			if (!loaded.isEmpty() && !CustomFontFileSyntheticBold(reg)) {
				gCustomFontFamilyCache[reg] = loaded.join(u", "_q);
			}
			for (const auto &family : loaded) {
				LOG(("Font: from '%1' loaded '%2'").arg(reg, family));
				pushUnique(family);
			}
			continue;
		}

		auto registeredAny = false;
		if (!reg.isEmpty()) {
			if (reg.startsWith(u"builtin:"_q)) {
				pushUnique(reg.mid(8).trimmed());
			} else if (auto data = loadRawFont(reg); !data.isEmpty()) {
				PatchStaticFontStyle(data, slotFamily, false);
				if (QFontDatabase::addApplicationFontFromData(data) >= 0) {
					registeredAny = true;
				}
			}
		}
		if (!bld.isEmpty()) {
			if (bld.startsWith(u"builtin:"_q)) {
				pushUnique(bld.mid(8).trimmed());
			} else if (auto data = loadRawFont(bld); !data.isEmpty()) {
				PatchStaticFontStyle(data, slotFamily, true);
				if (QFontDatabase::addApplicationFontFromData(data) >= 0) {
					registeredAny = true;
				}
			}
		}
		if (registeredAny) {
			pushUnique(slotFamily);
		}
	}
	if (families.isEmpty()) {
		return QString();
	}
	const auto primary = families.takeFirst();
	if (!families.isEmpty()) {
		QFont::insertSubstitutions(primary, families);
	}
	return primary;
}

QString InspectCustomFontFile(const QString &path) {
	if (path.startsWith(u"builtin:"_q)) {
		return path.mid(8).trimmed();
	}
	if (const auto i = gCustomFontFamilyCache.find(path);
			i != end(gCustomFontFamilyCache)) {
		return i->second;
	}
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return QString();
	}
	const auto data = file.readAll();
	if (data.isEmpty()) {
		return QString();
	}
	const auto id = QFontDatabase::addApplicationFontFromData(data);
	if (id < 0) {
		return QString();
	}
	const auto loaded = QFontDatabase::applicationFontFamilies(id);
	QFontDatabase::removeApplicationFont(id);
	const auto label = loaded.join(u", "_q);
	if (!label.isEmpty()) {
		gCustomFontFamilyCache[path] = label;
	}
	return label;
}

std::pair<int, int> CustomFontFileWeight(const QString &path) {
	const auto key = path.toStdString();
	if (const auto i = gCustomFontFileWeights.find(key);
			i != end(gCustomFontFileWeights) && i->second.size() >= 2) {
		return {
			std::clamp(i->second[0], 0, 900),
			std::clamp(i->second[1], 0, 900),
		};
	}
	return { 0, 0 };
}

void SetCustomFontFileWeight(
		const QString &path,
		int regularWeight,
		int boldWeight) {
	regularWeight = std::clamp(regularWeight, 0, 900);
	boldWeight = std::clamp(boldWeight, 0, 900);
	const auto key = path.toStdString();
	if (regularWeight == 0 && boldWeight == 0) {
		if (gCustomFontFileWeights.erase(key) == 0) {
			return;
		}
	} else {
		const auto val = std::vector<int>{ regularWeight, boldWeight };
		if (const auto i = gCustomFontFileWeights.find(key);
				i != end(gCustomFontFileWeights) && i->second == val) {
			return;
		}
		gCustomFontFileWeights[key] = val;
	}
	AyuSettings::save();
	gCustomFontFilesUpdates.fire({});
}

CustomFontRole CustomFontFileRole(const QString &path) {
	const auto key = path.toStdString();
	if (const auto i = gCustomFontFileRoles.find(key);
			i != end(gCustomFontFileRoles)) {
		if (i->second == int(CustomFontRole::RegularOnly)) {
			return CustomFontRole::RegularOnly;
		} else if (i->second == int(CustomFontRole::BoldOnly)) {
			return CustomFontRole::BoldOnly;
		}
	}
	return CustomFontRole::Both;
}

void SetCustomFontFileRole(const QString &path, CustomFontRole role) {
	const auto key = path.toStdString();
	if (role == CustomFontRole::Both) {
		if (gCustomFontFileRoles.erase(key) == 0) {
			return;
		}
	} else {
		if (const auto i = gCustomFontFileRoles.find(key);
				i != end(gCustomFontFileRoles) && i->second == int(role)) {
			return;
		}
		gCustomFontFileRoles[key] = int(role);
	}
	AyuSettings::save();
	gCustomFontFilesUpdates.fire({});
}

bool CustomFontFileSyntheticBold(const QString &path) {
	const auto key = path.toStdString();
	const auto i = gCustomFontFileSyntheticBold.find(key);
	return (i != end(gCustomFontFileSyntheticBold)) ? i->second : false;
}

void SetCustomFontFileSyntheticBold(const QString &path, bool enabled) {
	const auto key = path.toStdString();
	if (!enabled) {
		if (gCustomFontFileSyntheticBold.erase(key) == 0) {
			return;
		}
	} else {
		if (const auto i = gCustomFontFileSyntheticBold.find(key);
				i != end(gCustomFontFileSyntheticBold) && i->second) {
			return;
		}
		gCustomFontFileSyntheticBold[key] = true;
	}
	AyuSettings::save();
	gCustomFontFilesUpdates.fire({});
}

bool GithubAutoCheckUpdates() {
	return gGithubAutoCheckUpdates;
}

void SetGithubAutoCheckUpdates(bool enabled) {
	if (gGithubAutoCheckUpdates == enabled) {
		return;
	}
	gGithubAutoCheckUpdates = enabled;
	AyuSettings::save();
}

QString GithubUpdateIgnoredTag() {
	return gGithubUpdateIgnoredTag;
}

void SetGithubUpdateIgnoredTag(const QString &tag) {
	if (gGithubUpdateIgnoredTag == tag) {
		return;
	}
	gGithubUpdateIgnoredTag = tag;
	AyuSettings::save();
}

QString GithubUpdateEtag() {
	return gGithubUpdateEtag;
}

void SetGithubUpdateEtag(const QString &etag) {
	if (gGithubUpdateEtag == etag) {
		return;
	}
	gGithubUpdateEtag = etag;
	AyuSettings::save();
}

} // namespace AyuModSettings
