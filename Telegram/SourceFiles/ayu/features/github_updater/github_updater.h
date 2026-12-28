#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>

#include "rpl/event_stream.h"
#include "rpl/lifetime.h"

#include <memory>

class QFile;
class QCryptographicHash;
class QTimer;

namespace AyuGithubUpdater {

struct ReleaseInfo {
	QString tag;
	QString name;
	QString body;
	QString htmlUrl;
	QString assetName;
	QString assetUrl;
	QString assetSha256;
	qint64 assetSize = 0;
	qint64 publishedAt = 0;
};

enum class State {
	Idle,
	Checking,
	UpToDate,
	Available,
	Downloading,
	Ready,
	Applying,
	Failed,
};

struct Status {
	State state = State::Idle;
	ReleaseInfo release;
	qint64 received = 0;
	qint64 total = 0;
	QString error;
};

class Manager final : public QObject {
public:
	static Manager &Instance();

	Manager(const Manager &) = delete;
	Manager &operator=(const Manager &) = delete;

	void start();
	void setAutoCheckEnabled(bool enabled);
	void check(bool manual);
	void startDownload();
	void cancelDownload();
	void applyReadyUpdate();
	void showUpdateDialog();

	[[nodiscard]] Status status() const;
	[[nodiscard]] rpl::producer<> updates() const;
	[[nodiscard]] bool canInPlaceUpdate() const;
	[[nodiscard]] bool isBannerVisible() const;
	[[nodiscard]] qint64 buildCommitTime() const;

private:
	Manager();

	void cleanupStaleFiles();
	void scheduleAutoCheck();
	void handleCheckReply(bool manual);
	void handleDownloadReadyRead();
	void handleDownloadFinished();
	void applyWindowsUpdate(const QString &zipPath);
	void setStatus(Status next);
	void clearCheckReply();
	void clearDownloadReply();

	std::unique_ptr<QNetworkAccessManager> _manager;
	QTimer *_autoTimer = nullptr;
	QNetworkReply *_checkReply = nullptr;
	QNetworkReply *_downloadReply = nullptr;
	std::unique_ptr<QFile> _downloadFile;
	std::unique_ptr<QCryptographicHash> _downloadHash;
	QString _downloadPath;
	Status _status;
	rpl::event_stream<> _updates;
	rpl::lifetime _lifetime;

};

[[nodiscard]] bool IsEnabled();
void Init();

} // namespace AyuGithubUpdater
