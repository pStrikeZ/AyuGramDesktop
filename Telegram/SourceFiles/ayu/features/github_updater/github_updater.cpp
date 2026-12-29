#include "ayu/features/github_updater/github_updater.h"

#include "ayu/ayu_mod_settings.h"
#include "ayu/ayu_settings.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "core/local_url_handlers.h"
#include "core/update_checker.h"
#include "core/version.h"
#include "lang/lang_keys.h"
#include "mtproto/mtproto_proxy_data.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "window/window_controller.h"

#include <minizip/unzip.h>

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkRequest>

#ifdef Q_OS_WIN
#include <windows.h>
#endif // Q_OS_WIN

#include "ayu_build_commit_time.h"

#ifndef AYU_BUILD_COMMIT_TIME
#define AYU_BUILD_COMMIT_TIME 0ULL
#endif // AYU_BUILD_COMMIT_TIME
#ifndef AYU_BUILD_COMMIT_SHA
#define AYU_BUILD_COMMIT_SHA ""
#endif // AYU_BUILD_COMMIT_SHA

namespace AyuGithubUpdater {
namespace {

constexpr auto kLatestReleaseUrl =
	"https://api.github.com/repos/pStrikeZ/AyuGramDesktop/releases/latest";
constexpr auto kReleasesPageUrl =
	"https://github.com/pStrikeZ/AyuGramDesktop/releases";
constexpr auto kStartupDelayMs = 8 * 1000;
constexpr auto kAutoCheckIntervalMs = 6 * 60 * 60 * 1000;
constexpr auto kCheckTimeoutMs = 20 * 1000;
constexpr auto kTimestampToleranceSec = qint64(60);
constexpr auto kMaxReleaseNotesChars = 900;

[[nodiscard]] QNetworkProxy CurrentNetworkProxy() {
	if (!Core::IsAppLaunched()) {
		return QNetworkProxy(QNetworkProxy::DefaultProxy);
	}
	const auto &proxySettings = Core::App().settings().proxy();
	if (proxySettings.isEnabled()) {
		const auto proxy = proxySettings.selected();
		if (proxy.type == MTP::ProxyData::Type::Socks5
			|| proxy.type == MTP::ProxyData::Type::Http) {
			return MTP::ToNetworkProxy(MTP::ToDirectIpProxy(proxy));
		}
	}
	return QNetworkProxy(QNetworkProxy::DefaultProxy);
}

[[nodiscard]] bool IsRunningInFlatpak() {
#if !defined Q_OS_WIN && !defined Q_OS_MAC
	return QFileInfo::exists(u"/.flatpak-info"_q);
#else // !Q_OS_WIN && !Q_OS_MAC
	return false;
#endif // !Q_OS_WIN && !Q_OS_MAC
}

[[nodiscard]] QString ExpectedAssetSuffix() {
#ifdef Q_OS_WIN
#ifdef Q_PROCESSOR_ARM_64
	return u"-win-arm64.zip"_q;
#else // Q_PROCESSOR_ARM_64
	return u"-win-x64.zip"_q;
#endif // Q_PROCESSOR_ARM_64
#elif !defined Q_OS_MAC
	return u"-linux-x86_64.flatpak"_q;
#else // Q_OS_WIN || !Q_OS_MAC
	return QString();
#endif // Q_OS_WIN
}

[[nodiscard]] QString FormatTimestamp(qint64 secs) {
	if (secs <= 0) {
		return u"-"_q;
	}
	return QDateTime::fromSecsSinceEpoch(secs)
		.toLocalTime()
		.toString(u"yyyy-MM-dd HH:mm"_q);
}

[[nodiscard]] bool IsSameBuild(const ReleaseInfo &info) {
	auto normalizedTag = info.tag.trimmed();
	if (normalizedTag.startsWith(u'v', Qt::CaseInsensitive)) {
		normalizedTag.remove(0, 1);
	}
	const auto appVer = QString::fromLatin1(AppVersionStr).trimmed();
	if (!normalizedTag.isEmpty()
		&& !appVer.isEmpty()
		&& normalizedTag.compare(appVer, Qt::CaseInsensitive) == 0) {
		return true;
	}
	const auto sha = QString::fromLatin1(AYU_BUILD_COMMIT_SHA).trimmed();
	if (sha.size() >= 7) {
		if (info.tag.contains(sha, Qt::CaseInsensitive)
			|| info.name.contains(sha, Qt::CaseInsensitive)
			|| info.assetName.contains(sha, Qt::CaseInsensitive)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] QString TrimReleaseNotes(const QString &raw) {
	auto text = raw.trimmed();
	if (text.size() > kMaxReleaseNotesChars) {
		text = text.left(kMaxReleaseNotesChars).trimmed() + u"..."_q;
	}
	return text;
}

#ifdef Q_OS_WIN
struct QFileZipContext {
	QFile file;
	int error = 0;
};

voidpf ZCALLBACK QFileZipOpen64(voidpf opaque, const void *, int) {
	auto *ctx = static_cast<QFileZipContext*>(opaque);
	if (!ctx->file.open(QIODevice::ReadOnly)) {
		ctx->error = 1;
		return nullptr;
	}
	ctx->error = 0;
	return ctx;
}

uLong ZCALLBACK QFileZipRead(voidpf, voidpf stream, void *buf, uLong size) {
	auto *ctx = static_cast<QFileZipContext*>(stream);
	const auto read = ctx->file.read(static_cast<char*>(buf), qint64(size));
	if (read < 0) {
		ctx->error = 1;
		return 0;
	}
	return uLong(read);
}

ZPOS64_T ZCALLBACK QFileZipTell64(voidpf, voidpf stream) {
	auto *ctx = static_cast<QFileZipContext*>(stream);
	return ZPOS64_T(ctx->file.pos());
}

long ZCALLBACK QFileZipSeek64(
		voidpf,
		voidpf stream,
		ZPOS64_T offset,
		int origin) {
	auto *ctx = static_cast<QFileZipContext*>(stream);
	auto target = qint64(0);
	switch (origin) {
	case ZLIB_FILEFUNC_SEEK_SET: target = qint64(offset); break;
	case ZLIB_FILEFUNC_SEEK_CUR: target = ctx->file.pos() + qint64(offset); break;
	case ZLIB_FILEFUNC_SEEK_END: target = ctx->file.size() + qint64(offset); break;
	default: ctx->error = 1; return -1;
	}
	if (target < 0 || !ctx->file.seek(target)) {
		ctx->error = 1;
		return -1;
	}
	return 0;
}

int ZCALLBACK QFileZipClose(voidpf, voidpf stream) {
	auto *ctx = static_cast<QFileZipContext*>(stream);
	ctx->file.close();
	return 0;
}

int ZCALLBACK QFileZipError(voidpf, voidpf stream) {
	auto *ctx = static_cast<QFileZipContext*>(stream);
	return ctx->error;
}

[[nodiscard]] bool ExtractZipToDirectory(
		const QString &zipPath,
		const QString &destDir,
		QString &errorOut) {
	QFileZipContext ctx;
	ctx.file.setFileName(zipPath);

	zlib_filefunc64_def funcs = {};
	funcs.zopen64_file = &QFileZipOpen64;
	funcs.zread_file = &QFileZipRead;
	funcs.ztell64_file = &QFileZipTell64;
	funcs.zseek64_file = &QFileZipSeek64;
	funcs.zclose_file = &QFileZipClose;
	funcs.zerror_file = &QFileZipError;
	funcs.opaque = &ctx;

	const auto uf = unzOpen2_64("", &funcs);
	if (!uf) {
		errorOut = u"Failed to open update archive."_q;
		return false;
	}
	const auto closeGuard = gsl::finally([&] {
		unzClose(uf);
	});

	const auto cleanDest = QDir::cleanPath(destDir);
	if (!QDir().mkpath(cleanDest)) {
		errorOut = u"Failed to create staging directory."_q;
		return false;
	}

	if (unzGoToFirstFile(uf) != UNZ_OK) {
		errorOut = u"Update archive is empty."_q;
		return false;
	}

	auto buffer = QByteArray(64 * 1024, Qt::Uninitialized);
	do {
		unz_file_info64 info = {};
		char rawName[1024] = {};
		if (unzGetCurrentFileInfo64(
				uf,
				&info,
				rawName,
				sizeof(rawName) - 1,
				nullptr,
				0,
				nullptr,
				0) != UNZ_OK) {
			errorOut = u"Failed to read archive entry metadata."_q;
			return false;
		}
		auto entryName = QString::fromUtf8(rawName).replace(u'\\', u'/');
		while (entryName.startsWith(u'/')) {
			entryName.remove(0, 1);
		}
		if (entryName.isEmpty()) {
			continue;
		}
		const auto outPath = QDir::cleanPath(cleanDest + u'/' + entryName);
		if (outPath != cleanDest
			&& !outPath.startsWith(cleanDest + u'/')) {
			errorOut = u"Archive contains invalid path."_q;
			return false;
		}
		if (entryName.endsWith(u'/')) {
			if (!QDir().mkpath(outPath)) {
				errorOut = u"Failed to create archive subdirectory."_q;
				return false;
			}
		} else {
			if (!QDir().mkpath(QFileInfo(outPath).absolutePath())) {
				errorOut = u"Failed to create parent directory."_q;
				return false;
			}
			if (unzOpenCurrentFile(uf) != UNZ_OK) {
				errorOut = u"Failed to open archive entry."_q;
				return false;
			}
			auto outFile = QFile(outPath);
			if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				unzCloseCurrentFile(uf);
				errorOut = u"Failed to write extracted file."_q;
				return false;
			}
			while (true) {
				const auto n = unzReadCurrentFile(
					uf,
					buffer.data(),
					unsigned(buffer.size()));
				if (n < 0) {
					outFile.close();
					unzCloseCurrentFile(uf);
					errorOut = u"Failed to decompress archive entry."_q;
					return false;
				}
				if (n == 0) {
					break;
				}
				if (outFile.write(buffer.constData(), n) != n) {
					outFile.close();
					unzCloseCurrentFile(uf);
					errorOut = u"Disk write failed during extraction."_q;
					return false;
				}
			}
			outFile.close();
			if (unzCloseCurrentFile(uf) != UNZ_OK) {
				errorOut = u"CRC mismatch in archive entry."_q;
				return false;
			}
		}
		const auto next = unzGoToNextFile(uf);
		if (next == UNZ_END_OF_LIST_OF_FILE) {
			break;
		} else if (next != UNZ_OK) {
			errorOut = u"Archive iteration failed."_q;
			return false;
		}
	} while (true);

	return true;
}

bool MoveFileWin(
		const QString &from,
		const QString &to,
		bool allowCopy) {
	const auto fromW = QDir::toNativeSeparators(from).toStdWString();
	const auto toW = QDir::toNativeSeparators(to).toStdWString();
	const auto flags = DWORD(MOVEFILE_REPLACE_EXISTING)
		| (allowCopy ? DWORD(MOVEFILE_COPY_ALLOWED) : DWORD(0));
	return MoveFileExW(fromW.c_str(), toW.c_str(), flags) != 0;
}

[[nodiscard]] bool IsDirectoryWritable(const QString &dirPath) {
	const auto probe = QDir(dirPath).filePath(
		u".ayu_update_write_test_%1.tmp"_q.arg(GetCurrentProcessId()));
	auto file = QFile(probe);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return false;
	}
	file.close();
	file.remove();
	return true;
}
#endif // Q_OS_WIN

} // namespace

Manager &Manager::Instance() {
	static const auto instance = new Manager();
	return *instance;
}

Manager::Manager() = default;

void Manager::start() {
	cleanupStaleFiles();
	if (!_manager) {
		_manager = std::make_unique<QNetworkAccessManager>();
	}
	if (!_autoTimer) {
		_autoTimer = new QTimer(this);
		connect(_autoTimer, &QTimer::timeout, this, [=] {
			check(false);
		});
	}

	AyuSettings::getInstance().reduceNetworkActivityValue(
	) | rpl::on_next([=](bool disabled) {
		if (disabled) {
			_autoTimer->stop();
		} else {
			scheduleAutoCheck();
		}
	}, _lifetime);
}

void Manager::scheduleAutoCheck() {
	if (!AyuModSettings::GithubAutoCheckUpdates()
		|| AyuSettings::getInstance().reduceNetworkActivity()) {
		return;
	}
	QTimer::singleShot(kStartupDelayMs, this, [=] {
		if (AyuModSettings::GithubAutoCheckUpdates()
			&& !AyuSettings::getInstance().reduceNetworkActivity()) {
			check(false);
		}
	});
	_autoTimer->start(kAutoCheckIntervalMs);
}

void Manager::setAutoCheckEnabled(bool enabled) {
	AyuModSettings::SetGithubAutoCheckUpdates(enabled);
	if (enabled) {
		if (!AyuSettings::getInstance().reduceNetworkActivity()) {
			if (_autoTimer) {
				_autoTimer->start(kAutoCheckIntervalMs);
			}
			check(false);
		}
	} else {
		if (_autoTimer) {
			_autoTimer->stop();
		}
		clearCheckReply();
		if (_status.state == State::Checking) {
			setStatus({ .state = State::Idle });
		}
	}
}

void Manager::cleanupStaleFiles() {
#ifdef Q_OS_WIN
	const auto exeDir = cExeDir();
	if (!exeDir.isEmpty()) {
		auto it = QDirIterator(
			exeDir,
			QStringList{ u"*.old"_q },
			QDir::Files,
			QDirIterator::Subdirectories);
		while (it.hasNext()) {
			QFile::remove(it.next());
		}
	}
	const auto updateDir = cWorkingDir() + u"tupdates/github"_q;
	if (QDir(updateDir).exists()) {
		QDir(updateDir).removeRecursively();
	}
#endif // Q_OS_WIN
}

qint64 Manager::buildCommitTime() const {
	return qint64(AYU_BUILD_COMMIT_TIME);
}

bool Manager::canInPlaceUpdate() const {
#ifdef Q_OS_WIN
	if (cExeDir().isEmpty() || cExeName().isEmpty()) {
		return false;
	}
	return IsDirectoryWritable(cExeDir());
#else // Q_OS_WIN
	return false;
#endif // Q_OS_WIN
}

bool Manager::isBannerVisible() const {
	if (_status.state == State::Ready) {
		return true;
	}
	if (_status.state == State::Available && !canInPlaceUpdate()) {
		const auto ignored = AyuModSettings::GithubUpdateIgnoredTag();
		return _status.release.tag.isEmpty() || _status.release.tag != ignored;
	}
	return false;
}

Status Manager::status() const {
	return _status;
}

rpl::producer<> Manager::updates() const {
	return _updates.events();
}

void Manager::setStatus(Status next) {
	_status = std::move(next);
	_updates.fire({});
}

void Manager::clearCheckReply() {
	if (_checkReply) {
		_checkReply->disconnect(this);
		_checkReply->abort();
		_checkReply->deleteLater();
		_checkReply = nullptr;
	}
}

void Manager::clearDownloadReply() {
	if (_downloadReply) {
		_downloadReply->disconnect(this);
		_downloadReply->abort();
		_downloadReply->deleteLater();
		_downloadReply = nullptr;
	}
	if (_downloadFile) {
		_downloadFile->close();
		_downloadFile.reset();
	}
	_downloadHash.reset();
}

void Manager::check(bool manual) {
	if (_status.state == State::Downloading
		|| _status.state == State::Applying
		|| _status.state == State::Ready) {
		return;
	}
	if (!_manager) {
		_manager = std::make_unique<QNetworkAccessManager>();
	}
	clearCheckReply();
	_manager->setProxy(CurrentNetworkProxy());

	auto next = _status;
	next.state = State::Checking;
	next.error.clear();
	setStatus(std::move(next));

	auto request = QNetworkRequest(QUrl(QString::fromLatin1(kLatestReleaseUrl)));
	request.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::NoLessSafeRedirectPolicy);
	request.setTransferTimeout(kCheckTimeoutMs);
	request.setHeader(
		QNetworkRequest::UserAgentHeader,
		u"AyuGramDesktop/"_q + QString::fromLatin1(AppVersionStr));
	request.setRawHeader("Accept", "application/vnd.github+json");
	request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
	if (!manual) {
		const auto etag = AyuModSettings::GithubUpdateEtag();
		if (!etag.isEmpty()) {
			request.setRawHeader("If-None-Match", etag.toUtf8());
		}
	}

	_checkReply = _manager->get(request);
	connect(_checkReply, &QNetworkReply::finished, this, [=] {
		handleCheckReply(manual);
	});
}

void Manager::handleCheckReply(bool manual) {
	if (!_checkReply) {
		return;
	}
	const auto reply = _checkReply;
	_checkReply = nullptr;
	const auto guard = gsl::finally([=] {
		reply->deleteLater();
	});

	const auto httpCode = reply->attribute(
		QNetworkRequest::HttpStatusCodeAttribute).toInt();
	if (httpCode == 304) {
		setStatus({ .state = State::UpToDate });
		return;
	}
	if (reply->error() != QNetworkReply::NoError || httpCode >= 400) {
		const auto err = (httpCode == 404)
			? tr::ayu_ModUpdaterNoRelease(tr::now)
			: reply->errorString();
		setStatus({ .state = State::Failed, .error = err });
		return;
	}

	const auto etag = QString::fromUtf8(reply->rawHeader("ETag")).trimmed();
	if (!etag.isEmpty()) {
		AyuModSettings::SetGithubUpdateEtag(etag);
	}

	auto parseError = QJsonParseError{};
	const auto doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		const auto err = u"Invalid GitHub API response."_q;
		setStatus({ .state = State::Failed, .error = err });
		return;
	}

	const auto root = doc.object();
	ReleaseInfo info;
	info.tag = root.value(u"tag_name"_q).toString().trimmed();
	info.name = root.value(u"name"_q).toString().trimmed();
	info.body = root.value(u"body"_q).toString();
	info.htmlUrl = root.value(u"html_url"_q).toString().trimmed();
	if (info.htmlUrl.isEmpty()) {
		info.htmlUrl = QString::fromLatin1(kReleasesPageUrl);
	}

	auto tsStr = root.value(u"published_at"_q).toString().trimmed();
	if (tsStr.isEmpty()) {
		tsStr = root.value(u"created_at"_q).toString().trimmed();
	}
	const auto dt = QDateTime::fromString(tsStr, Qt::ISODate);
	info.publishedAt = dt.isValid() ? dt.toSecsSinceEpoch() : 0;

	const auto expectedSuffix = ExpectedAssetSuffix();
	if (!expectedSuffix.isEmpty()) {
		const auto assets = root.value(u"assets"_q).toArray();
		for (const auto &val : assets) {
			const auto obj = val.toObject();
			const auto name = obj.value(u"name"_q).toString();
			if (name.endsWith(expectedSuffix, Qt::CaseInsensitive)) {
				info.assetName = name;
				info.assetUrl = obj.value(u"browser_download_url"_q).toString();
				info.assetSize = qint64(obj.value(u"size"_q).toDouble(0));
				const auto digest = obj.value(u"digest"_q).toString().trimmed();
				if (digest.startsWith(u"sha256:"_q, Qt::CaseInsensitive)) {
					info.assetSha256 = digest.mid(7).trimmed().toLower();
				}
				break;
			}
		}
	}

	const auto localTime = buildCommitTime();
	const auto isNewer = !IsSameBuild(info)
		&& (info.publishedAt > 0)
		&& (localTime == 0 || info.publishedAt > localTime + kTimestampToleranceSec);
	if (!isNewer) {
		setStatus({ .state = State::UpToDate, .release = std::move(info) });
		return;
	}

	setStatus({ .state = State::Available, .release = info });

	if (!manual
		&& !info.tag.isEmpty()
		&& info.tag == AyuModSettings::GithubUpdateIgnoredTag()) {
		return;
	}
	if (canInPlaceUpdate()
		&& !info.assetUrl.isEmpty()
		&& info.assetName.endsWith(u".zip"_q, Qt::CaseInsensitive)) {
		startDownload();
	}
}

void Manager::applyReadyUpdate() {
	if (_status.state == State::Ready) {
		applyWindowsUpdate(_downloadPath);
		return;
	}
	if (_status.state == State::Available) {
		if (canInPlaceUpdate()
			&& !_status.release.assetUrl.isEmpty()
			&& _status.release.assetName.endsWith(u".zip"_q, Qt::CaseInsensitive)) {
			startDownload();
		} else {
			showUpdateDialog();
		}
	}
}

void Manager::showUpdateDialog() {
	if (!Core::IsAppLaunched()) {
		return;
	}
	const auto window = Core::App().activePrimaryWindow();
	if (!window) {
		return;
	}
	const auto info = _status.release;
	if (info.tag.isEmpty() && info.htmlUrl.isEmpty()) {
		return;
	}
	const auto canSelfUpdate = canInPlaceUpdate()
		&& !info.assetUrl.isEmpty()
		&& info.assetName.endsWith(u".zip"_q, Qt::CaseInsensitive);
	const auto isFlatpak = IsRunningInFlatpak();

	window->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::ayu_ModUpdaterAvailableTitle());
		box->setWidth(st::boxWideWidth);

		auto lines = QStringList();
		lines.push_back(tr::ayu_ModUpdaterVersionLine(
			tr::now,
			lt_version,
			info.tag.isEmpty() ? info.name : info.tag));
		lines.push_back(tr::ayu_ModUpdaterPublishedLine(
			tr::now,
			lt_time,
			FormatTimestamp(info.publishedAt)));
		lines.push_back(tr::ayu_ModUpdaterCurrentBuildLine(
			tr::now,
			lt_time,
			FormatTimestamp(buildCommitTime())));
		if (!info.assetName.isEmpty()) {
			const auto assetLine = (info.assetSize > 0)
				? u"%1 (%2)"_q.arg(
					info.assetName,
					Ui::FormatSizeText(info.assetSize))
				: info.assetName;
			lines.push_back(tr::ayu_ModUpdaterPackageLine(
				tr::now,
				lt_file,
				assetLine));
		}
		if (isFlatpak) {
			lines.push_back(QString());
			lines.push_back(tr::ayu_ModUpdaterFlatpakHint(tr::now));
		}
		const auto notes = TrimReleaseNotes(info.body);
		if (!notes.isEmpty()) {
			lines.push_back(QString());
			lines.push_back(notes);
		}

		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				lines.join(u'\n'),
				st::boxLabel));

		if (canSelfUpdate) {
			const auto openBtn = box->addRow(
				object_ptr<Ui::SettingsButton>(
					box,
					tr::ayu_ModUpdaterOpenRelease(),
					st::settingsButtonNoIcon),
				style::margins(0, st::defaultVerticalListSkip, 0, 0));
			openBtn->setClickedCallback([=] {
				File::OpenUrl(info.htmlUrl);
			});
			box->addButton(tr::ayu_ModUpdaterUpdateNow(), [=] {
				box->closeBox();
				startDownload();
			});
		} else {
			box->addButton(tr::ayu_ModUpdaterOpenRelease(), [=] {
				File::OpenUrl(info.htmlUrl);
				box->closeBox();
			});
		}

		if (!info.tag.isEmpty()) {
			box->addLeftButton(tr::ayu_ModUpdaterIgnore(), [=] {
				AyuModSettings::SetGithubUpdateIgnoredTag(info.tag);
				_updates.fire({});
				box->closeBox();
			});
		}
		box->addButton(tr::lng_cancel(), [=] {
			box->closeBox();
		});
	}));
}

void Manager::startDownload() {
#ifdef Q_OS_WIN
	const auto info = _status.release;
	if (info.assetUrl.isEmpty() || !canInPlaceUpdate()) {
		File::OpenUrl(
			info.htmlUrl.isEmpty()
				? QString::fromLatin1(kReleasesPageUrl)
				: info.htmlUrl);
		return;
	}
	if (!_manager) {
		_manager = std::make_unique<QNetworkAccessManager>();
	}
	clearDownloadReply();
	_manager->setProxy(CurrentNetworkProxy());

	const auto updateDir = cWorkingDir() + u"tupdates/github"_q;
	QDir(updateDir).removeRecursively();
	if (!QDir().mkpath(updateDir)) {
		setStatus({
			.state = State::Failed,
			.release = info,
			.error = u"Failed to create update directory."_q,
		});
		return;
	}

	_downloadPath = updateDir + u"/package.zip"_q;
	_downloadFile = std::make_unique<QFile>(_downloadPath);
	if (!_downloadFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		_downloadFile.reset();
		setStatus({
			.state = State::Failed,
			.release = info,
			.error = u"Failed to open download file."_q,
		});
		return;
	}
	_downloadHash = std::make_unique<QCryptographicHash>(
		QCryptographicHash::Sha256);

	setStatus({
		.state = State::Downloading,
		.release = info,
		.received = 0,
		.total = info.assetSize,
	});

	auto request = QNetworkRequest(QUrl(info.assetUrl));
	request.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::NoLessSafeRedirectPolicy);
	request.setHeader(
		QNetworkRequest::UserAgentHeader,
		u"AyuGramDesktop/"_q + QString::fromLatin1(AppVersionStr));

	_downloadReply = _manager->get(request);
	connect(_downloadReply, &QNetworkReply::readyRead, this, [=] {
		handleDownloadReadyRead();
	});
	connect(
		_downloadReply,
		&QNetworkReply::downloadProgress,
		this,
		[=](qint64 received, qint64 total) {
			if (_status.state != State::Downloading) {
				return;
			}
			auto next = _status;
			next.received = received;
			if (total > 0) {
				next.total = total;
			}
			setStatus(std::move(next));
		});
	connect(_downloadReply, &QNetworkReply::finished, this, [=] {
		handleDownloadFinished();
	});
#else // Q_OS_WIN
	File::OpenUrl(
		_status.release.htmlUrl.isEmpty()
			? QString::fromLatin1(kReleasesPageUrl)
			: _status.release.htmlUrl);
#endif // Q_OS_WIN
}

void Manager::cancelDownload() {
	if (_status.state == State::Downloading) {
		clearDownloadReply();
		if (!_downloadPath.isEmpty()) {
			QFile::remove(_downloadPath);
		}
		auto next = _status;
		next.state = State::Available;
		next.received = 0;
		setStatus(std::move(next));
	}
}

void Manager::handleDownloadReadyRead() {
	if (!_downloadReply || !_downloadFile) {
		return;
	}
	const auto chunk = _downloadReply->readAll();
	if (chunk.isEmpty()) {
		return;
	}
	if (_downloadHash) {
		_downloadHash->addData(chunk);
	}
	if (_downloadFile->write(chunk) != chunk.size()) {
		const auto info = _status.release;
		clearDownloadReply();
		setStatus({
			.state = State::Failed,
			.release = info,
			.error = u"Failed to write downloaded update."_q,
		});
	}
}

void Manager::handleDownloadFinished() {
	if (!_downloadReply) {
		return;
	}
	handleDownloadReadyRead();

	const auto reply = _downloadReply;
	_downloadReply = nullptr;
	const auto guard = gsl::finally([=] {
		reply->deleteLater();
	});

	const auto info = _status.release;
	if (_downloadFile) {
		_downloadFile->flush();
		_downloadFile->close();
		_downloadFile.reset();
	}
	const auto actualSha256 = _downloadHash
		? QString::fromLatin1(_downloadHash->result().toHex()).toLower()
		: QString();
	_downloadHash.reset();

	if (reply->error() != QNetworkReply::NoError) {
		setStatus({
			.state = State::Failed,
			.release = info,
			.error = reply->errorString(),
		});
		return;
	}

	const auto downloadedSize = QFileInfo(_downloadPath).size();
	if (downloadedSize <= 0
		|| (info.assetSize > 0 && downloadedSize != info.assetSize)) {
		setStatus({
			.state = State::Failed,
			.release = info,
			.error = u"Downloaded package size mismatch."_q,
		});
		return;
	}
	if (!info.assetSha256.isEmpty() && actualSha256 != info.assetSha256) {
		setStatus({
			.state = State::Failed,
			.release = info,
			.error = u"Downloaded package SHA-256 mismatch."_q,
		});
		return;
	}

	setStatus({
		.state = State::Ready,
		.release = info,
		.received = downloadedSize,
		.total = downloadedSize,
	});
}

void Manager::applyWindowsUpdate(const QString &zipPath) {
#ifdef Q_OS_WIN
	const auto info = _status.release;
	setStatus({ .state = State::Applying, .release = info });

	const auto stageDir = cWorkingDir() + u"tupdates/github/stage"_q;
	QDir(stageDir).removeRecursively();

	auto error = QString();
	if (!ExtractZipToDirectory(zipPath, stageDir, error)) {
		setStatus({ .state = State::Failed, .release = info, .error = error });
		return;
	}

	const auto stagedExe = QDir(stageDir).filePath(cExeName());
	if (!QFileInfo::exists(stagedExe) || QFileInfo(stagedExe).size() <= 0) {
		setStatus({
			.state = State::Failed,
			.release = info,
			.error = u"Update archive does not contain "_q + cExeName(),
		});
		return;
	}

	const auto exeDir = QDir::cleanPath(cExeDir());
	struct MovedEntry {
		QString target;
		QString backup;
		bool hadExisting = false;
	};
	auto moved = std::vector<MovedEntry>();

	const auto rollback = [&] {
		for (auto i = int(moved.size()) - 1; i >= 0; --i) {
			QFile::remove(moved[i].target);
			if (moved[i].hadExisting) {
				MoveFileWin(moved[i].backup, moved[i].target, false);
			}
		}
	};

	auto it = QDirIterator(
		stageDir,
		QDir::Files,
		QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const auto srcPath = it.next();
		const auto relPath = QDir(stageDir).relativeFilePath(srcPath);
		const auto targetPath = QDir(exeDir).filePath(relPath);
		const auto backupPath = targetPath + u".old"_q;

		if (!QDir().mkpath(QFileInfo(targetPath).absolutePath())) {
			rollback();
			setStatus({
				.state = State::Failed,
				.release = info,
				.error = u"Failed to prepare target directory."_q,
			});
			return;
		}

		const auto hadExisting = QFileInfo::exists(targetPath);
		if (hadExisting) {
			QFile::remove(backupPath);
			// WHY: Windows allows renaming a running executable/DLL in place,
			// letting us move the new binary into its slot without Updater.exe.
			if (!MoveFileWin(targetPath, backupPath, false)) {
				rollback();
				setStatus({
					.state = State::Failed,
					.release = info,
					.error = u"Failed to backup "_q + relPath,
				});
				return;
			}
		}
		if (!MoveFileWin(srcPath, targetPath, true)) {
			if (hadExisting) {
				MoveFileWin(backupPath, targetPath, false);
			}
			rollback();
			setStatus({
				.state = State::Failed,
				.release = info,
				.error = u"Failed to install "_q + relPath,
			});
			return;
		}
		moved.push_back({
			.target = targetPath,
			.backup = backupPath,
			.hadExisting = hadExisting,
		});
	}

	cSetRestarting(true);
	Core::Quit();
#else // Q_OS_WIN
	Q_UNUSED(zipPath);
#endif // Q_OS_WIN
}

bool IsEnabled() {
#if defined OS_WIN_STORE || defined OS_MAC_STORE
	return false;
#else // OS_WIN_STORE || OS_MAC_STORE
	return Core::UpdaterDisabled();
#endif // OS_WIN_STORE || OS_MAC_STORE
}

void Init() {
	if (IsEnabled()) {
		Manager::Instance().start();
	}
}

} // namespace AyuGithubUpdater
