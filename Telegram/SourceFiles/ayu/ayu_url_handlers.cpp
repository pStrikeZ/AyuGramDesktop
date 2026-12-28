// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ayu_url_handlers.h"

#include "ayu/ayu_mod_settings.h"

#include "ayu/ui/settings/settings_main.h"
#include "ayu/utils/telegram_helpers.h"
#include "base/qthelp_url.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "core/click_handler_types.h"
#include "core/core_settings.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "main/main_session.h"
#include "mtproto/mtproto_proxy_data.h"
#include "settings/settings_builder.h"
#include "styles/style_layers.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/donate_info_box.h"
#include "ui/layers/generic_box.h"
#include "ui/toast/toast.h"
#include "ui/widgets/labels.h"
#include "window/window_controller.h"
#include "lang_auto.h"
#include "mainwindow.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QUrlQuery>
#include <QtGui/QDesktopServices>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace AyuUrlHandlers {
namespace {

constexpr auto kEasterEggToastDuration = crl::time(500);

struct ResolvedSetting {
	QString controlId;
	::Settings::Type section = ::Settings::AyuMain::Id();
};

[[nodiscard]] ResolvedSetting ResolveSetting(
		const QString &controlId,
		not_null<::Main::Session*> session) {
	const auto &registry = ::Settings::Builder::SearchRegistry::Instance();
	const auto entries = registry.collectAll(session);
	for (const auto &entry : entries) {
		if (!entry.section) {
			continue;
		}
		if (entry.id == controlId || entry.altIds.contains(controlId)) {
			return {
				.controlId = entry.id,
				.section = entry.section,
			};
		}
	}
	return { .controlId = controlId };
}

} // namespace

bool ResolveUser(
		Window::SessionController *controller,
		const Match &match,
		const QVariant &context) {
	if (!controller) {
		return false;
	}
	const auto params = url_parse_params(
		match->captured(1),
		qthelp::UrlParamNameTransform::ToLower);
	const auto userId = params.value(u"id"_q).toLongLong();
	if (!userId) {
		return false;
	}
	searchUserById(
		userId,
		&controller->session(),
		crl::guard(controller, [=](const QString &title, PeerData *data) {
			if (data) {
				controller->showPeerInfo(data);
				return;
			}

			Core::App().hideMediaView();
			controller->show(
				Ui::MakeInformBox(tr::ayu_UserNotFoundMessage()));
		}));

	return true;
}

bool ResolveChat(
		Window::SessionController *controller,
		const Match &match,
		const QVariant &context) {
	if (!controller) {
		return false;
	}
	const auto params = url_parse_params(
		match->captured(1),
		qthelp::UrlParamNameTransform::ToLower);
	const auto chatId = params.value(u"id"_q).toLongLong();
	if (!chatId) {
		return false;
	}
	searchChatById(
		chatId,
		&controller->session(),
		crl::guard(controller, [=](const QString &title, PeerData *data) {
			if (data) {
				controller->showPeerHistory(data);
				return;
			}

			Core::App().hideMediaView();
			controller->show(
				Ui::MakeInformBox(tr::ayu_UserNotFoundMessage()));
		}));

	return true;
}

bool HandleAyu(
		Window::SessionController *controller,
		const Match &match,
		const QVariant &context) {
	if (!controller) {
		return false;
	}

	const auto section = match->captured(1).mid(1).toLower();
	if (section == u"settings"_q
		|| section == u"preferences"_q
		|| section == u"prefs"_q) {
		controller->showSettings(::Settings::AyuMain::Id());
		controller->window().activate();
	} else {
		controller->showToast(u":3"_q, kEasterEggToastDuration);
	}
	return true;
}

bool HandleSupport(
		Window::SessionController *controller,
		const Match &match,
		const QVariant &context) {
	if (!controller) {
		return false;
	}
	controller->show(Box(Ui::FillDonateInfoBox, controller));
	return true;
}

bool HandleAyuSettings(
		Window::SessionController *controller,
		const Match &match,
		const QVariant &context) {
	if (!controller) {
		return false;
	}

	const auto params = url_parse_params(
		match->captured(1),
		qthelp::UrlParamNameTransform::ToLower);
	const auto settingName = params.value(u"s"_q);

	if (settingName.isEmpty()) {
		controller->showSettings(::Settings::AyuMain::Id());
	} else {
		const auto resolved = ResolveSetting(
			u"ayu/"_q + settingName,
			&controller->session());
		controller->window().setHighlightControlId(resolved.controlId);
		controller->showSettings(resolved.section);
	}
	controller->window().activate();
	return true;
}

bool TryHandleSpotify(const QString &url) {
	if (!url.contains(u"spotify.com"_q)) {
		return false;
	}

	// docs on their url scheme
	// https://www.iana.org/assignments/uri-schemes/prov/spotify

	using namespace qthelp;
	constexpr auto matchOptions = RegExOption::CaseInsensitive;
	// https://regex101.com/r/l4Ogzf/2
	const auto match = regex_match(
		u"^(https?:\\/\\/)?([a-zA-Z0-9_]+)\\.spotify\\.com\\/(?<type>track|album|artist|user|playlist)\\/(?<identifier>[a-zA-Z0-9_\\/]+?)((\\?si=.+)?)$"_q,
		url,
		matchOptions);
	if (match) {
		const auto type = match->captured("type").toLower();
		const auto identifier = match->captured("identifier").replace(u'/', u':');

		// '/' -> ':' for links like:
		// https://open.spotify.com/user/1185903410/playlist/6YAnJeVC7tgOiocOG23Dd
		// so it'll look like
		// spotify:user:1185903410:playlist:6YAnJeVC7tgOiocOG23Dd

		const auto res = u"spotify:%1:%2"_q.arg(type, identifier);

		return QDesktopServices::openUrl(QUrl(res));
	}

	return false;
}

namespace {

constexpr auto kTcoMaxHops = 5;
constexpr auto kTcoTimeoutMs = 10'000;

[[nodiscard]] bool MatchesCustomOrBaseHost(
		const QString &host,
		const QString &configured) {
	if (configured.isEmpty()) {
		return false;
	}
	if (host == configured) {
		return true;
	}
	if (configured.startsWith(u"i."_q)) {
		const auto base = configured.mid(2);
		if (host == base || host == (u"www."_q + base)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool IsTwitterFamilyHost(const QString &host) {
	return host == u"x.com"_q
		|| host == u"www.x.com"_q
		|| host == u"mobile.x.com"_q
		|| host == u"twitter.com"_q
		|| host == u"www.twitter.com"_q
		|| host == u"mobile.twitter.com"_q
		|| host == u"fixupx.com"_q
		|| host == u"www.fixupx.com"_q
		|| host == u"i.fixupx.com"_q
		|| host == u"xfixup.com"_q
		|| host == u"www.xfixup.com"_q
		|| host == u"i.xfixup.com"_q
		|| host == u"fxtwitter.com"_q
		|| host == u"www.fxtwitter.com"_q
		|| host == u"i.fxtwitter.com"_q
		|| host == u"twittpr.com"_q
		|| host == u"www.twittpr.com"_q
		|| host == u"i.twittpr.com"_q
		|| MatchesCustomOrBaseHost(
			host,
			AyuModSettings::FxEmbedTwitterDomain());
}

[[nodiscard]] bool IsBlueskyFamilyHost(const QString &host) {
	return host == u"bsky.app"_q
		|| host == u"www.bsky.app"_q
		|| host == u"fxbsky.app"_q
		|| host == u"www.fxbsky.app"_q
		|| host == u"i.fxbsky.app"_q
		|| MatchesCustomOrBaseHost(
			host,
			AyuModSettings::FxEmbedBlueskyDomain());
}

void ApplyTranslateSuffix(
		QUrl &url,
		const QRegularExpression &postPathRe,
		const QString &lang) {
	if (lang.isEmpty()) {
		return;
	}
	auto path = url.path();
	while (path.endsWith(u'/') && path.size() > 1) {
		path.chop(1);
	}
	if (postPathRe.match(path).hasMatch()) {
		url.setPath(path + u'/' + lang);
	}
}

void OpenOriginalExternal(const QString &originalUrl, const QVariant &context) {
	auto my = context.value<ClickHandlerContext>();
	my.ignoreIv = true;
	const auto updated = QVariant::fromValue(my);
	if (my.forceExternalUrlConfirmation) {
		HiddenUrlClickHandler::Open(originalUrl, updated);
	} else {
		UrlClickHandler::Open(originalUrl, updated);
	}
}

void ShowFxEmbedFailDialog(
		base::weak_ptr<Window::SessionController> weakController,
		const QString &originalUrl,
		const QVariant &context,
		Fn<void()> onRetry) {
	const auto controller = weakController.get();
	if (!controller) {
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::ayu_ModFxEmbedIvFailTitle());
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::ayu_ModFxEmbedIvFailText(
				tr::now,
				lt_link,
				originalUrl),
			st::boxLabel));
		box->addLeftButton(tr::ayu_ModFxEmbedIvOpenOrigin(), [=] {
			box->closeBox();
			OpenOriginalExternal(originalUrl, context);
		});
		box->addButton(tr::ayu_ModFxEmbedIvRetry(), [=] {
			box->closeBox();
			if (onRetry) {
				onRetry();
			}
		});
		box->addButton(tr::lng_cancel(), [=] {
			box->closeBox();
		});
	}));
}

void OpenFxEmbedRewritten(
		base::weak_ptr<Window::SessionController> weakController,
		const QString &originalUrl,
		const QString &rewrittenUrl,
		const QVariant &context,
		Iv::Instance::ShownCallback shown) {
	const auto controller = weakController.get();
	if (!controller) {
		return;
	}
	Core::App().iv().openWithIvPreferred(
		controller,
		rewrittenUrl,
		context,
		shown,
		[=] {
			ShowFxEmbedFailDialog(
				weakController,
				originalUrl,
				context,
				[=] {
					const auto latest = RewriteTwitterToFixupx(originalUrl);
					OpenFxEmbedRewritten(
						weakController,
						originalUrl,
						latest.isEmpty() ? rewrittenUrl : latest,
						context,
						shown);
				});
		});
}

[[nodiscard]] QNetworkProxy CurrentAppNetworkProxy() {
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

[[nodiscard]] QString ExtractHtmlRedirectTarget(const QByteArray &body) {
	const auto text = QString::fromUtf8(body);
	static const auto kMetaRe = QRegularExpression(
		uR"(<meta[^>]+http-equiv\s*=\s*["']?refresh["']?[^>]+content\s*=\s*["'][^"']*url=([^"'\s>]+))"_q,
		QRegularExpression::CaseInsensitiveOption);
	if (const auto m = kMetaRe.match(text); m.hasMatch()) {
		return m.captured(1).trimmed();
	}
	static const auto kJsRe = QRegularExpression(
		uR"(location\.replace\(\s*["'](https?://[^"']+)["']\s*\))"_q,
		QRegularExpression::CaseInsensitiveOption);
	if (const auto m = kJsRe.match(text); m.hasMatch()) {
		return m.captured(1).trimmed();
	}
	return QString();
}

void ResolveTcoAndOpen(
		base::weak_ptr<Window::SessionController> weakController,
		const QString &originalUrl,
		const QVariant &context,
		Iv::Instance::ShownCallback shown) {
	const auto controller = weakController.get();
	if (!controller) {
		return;
	}
	Ui::Toast::Show(tr::ayu_ModFxEmbedResolvingTco(tr::now));
	auto nam = std::make_shared<QNetworkAccessManager>();
	nam->setProxy(CurrentAppNetworkProxy());

	const auto fail = [=] {
		ShowFxEmbedFailDialog(
			weakController,
			originalUrl,
			context,
			[=] {
				ResolveTcoAndOpen(weakController, originalUrl, context, shown);
			});
	};

	const auto step = std::make_shared<Fn<void(QUrl, int, bool)>>();
	*step = [=](QUrl currentUrl, int hop, bool useGet) {
		if (!weakController.get()) {
			*step = nullptr;
			return;
		}
		if (hop >= kTcoMaxHops || !currentUrl.isValid() || !IsWebUrl(currentUrl)) {
			*step = nullptr;
			fail();
			return;
		}
		auto request = QNetworkRequest(currentUrl);
		request.setAttribute(
			QNetworkRequest::RedirectPolicyAttribute,
			QNetworkRequest::ManualRedirectPolicy);
		request.setTransferTimeout(kTcoTimeoutMs);
		request.setHeader(
			QNetworkRequest::UserAgentHeader,
			u"Mozilla/5.0"_q);
		auto *reply = useGet ? nam->get(request) : nam->head(request);
		QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
			const auto guard = gsl::finally([=] {
				reply->deleteLater();
			});
			if (!weakController.get()) {
				*step = nullptr;
				return;
			}
			const auto redirectAttr = reply->attribute(
				QNetworkRequest::RedirectionTargetAttribute).toUrl();
			const auto locationHeader = QString::fromUtf8(
				reply->rawHeader("Location")).trimmed();
			auto nextUrl = redirectAttr.isValid()
				? currentUrl.resolved(redirectAttr)
				: (!locationHeader.isEmpty()
					? currentUrl.resolved(QUrl::fromUserInput(locationHeader))
					: QUrl());
			if (!nextUrl.isValid() && !useGet) {
				(*step)(currentUrl, hop, true);
				return;
			}
			if (!nextUrl.isValid() && useGet) {
				const auto extracted = ExtractHtmlRedirectTarget(reply->readAll());
				if (!extracted.isEmpty()) {
					nextUrl = currentUrl.resolved(QUrl::fromUserInput(extracted));
				}
			}
			if (!nextUrl.isValid() || !IsWebUrl(nextUrl)) {
				*step = nullptr;
				fail();
				return;
			}
			const auto nextHost = nextUrl.host().toLower();
			if (nextHost == u"t.co"_q || nextHost == u"www.t.co"_q) {
				(*step)(nextUrl, hop + 1, false);
				return;
			}
			*step = nullptr;
			const auto resolved = nextUrl.toString(QUrl::FullyEncoded);
			const auto rewritten = RewriteTwitterToFixupx(resolved);
			if (!rewritten.isEmpty()) {
				OpenFxEmbedRewritten(
					weakController,
					resolved,
					rewritten,
					context,
					shown);
			} else {
				OpenOriginalExternal(resolved, context);
			}
		});
	};
	(*step)(QUrl::fromUserInput(originalUrl), 0, false);
}

} // namespace

QString RewriteTwitterToFixupx(const QString &url) {
	if (!AyuModSettings::TwitterFixupxIv()) {
		return QString();
	}
	const auto parsed = QUrl::fromUserInput(url);
	if (!parsed.isValid() || !IsWebUrl(parsed)) {
		return QString();
	}
	const auto host = parsed.host().toLower();
	const auto lang = AyuModSettings::FxEmbedTranslateLang();

	if (IsTwitterFamilyHost(host)) {
		auto rewritten = parsed;
		rewritten.setScheme(u"https"_q);
		rewritten.setHost(AyuModSettings::FxEmbedTwitterDomain());
		auto query = QUrlQuery(rewritten);
		query.removeAllQueryItems(u"s"_q);
		query.removeAllQueryItems(u"t"_q);
		rewritten.setQuery(query);
		static const auto kTwitterStatusRe = QRegularExpression(
			u"^/[^/]+/status/\\d+(?:/(?:photo|video)/\\d+)?$"_q,
			QRegularExpression::CaseInsensitiveOption);
		ApplyTranslateSuffix(rewritten, kTwitterStatusRe, lang);
		return rewritten.toString(QUrl::FullyEncoded);
	}

	if (AyuModSettings::FxEmbedBlueskyIv() && IsBlueskyFamilyHost(host)) {
		auto rewritten = parsed;
		rewritten.setScheme(u"https"_q);
		rewritten.setHost(AyuModSettings::FxEmbedBlueskyDomain());
		static const auto kBlueskyPostRe = QRegularExpression(
			u"^/profile/[^/]+/post/[^/]+(?:/photo/\\d+)?$"_q,
			QRegularExpression::CaseInsensitiveOption);
		ApplyTranslateSuffix(rewritten, kBlueskyPostRe, lang);
		return rewritten.toString(QUrl::FullyEncoded);
	}

	return QString();
}

bool IsTcoShortUrl(const QString &url) {
	if (!AyuModSettings::TwitterFixupxIv()
		|| !AyuModSettings::FxEmbedResolveTco()) {
		return false;
	}
	const auto parsed = QUrl::fromUserInput(url);
	if (!parsed.isValid() || !IsWebUrl(parsed)) {
		return false;
	}
	const auto host = parsed.host().toLower();
	return (host == u"t.co"_q || host == u"www.t.co"_q)
		&& parsed.path().size() > 1;
}

bool ShouldOpenWithFxEmbedIv(const QString &url) {
	return !RewriteTwitterToFixupx(url).isEmpty() || IsTcoShortUrl(url);
}

bool TryOpenFxEmbedIv(
		not_null<Window::SessionController*> controller,
		const QString &url,
		const QVariant &context,
		Iv::Instance::ShownCallback shown) {
	const auto weakController = base::make_weak(controller);
	if (const auto rewritten = RewriteTwitterToFixupx(url);
		!rewritten.isEmpty()) {
		OpenFxEmbedRewritten(weakController, url, rewritten, context, shown);
		return true;
	}
	if (IsTcoShortUrl(url)) {
		ResolveTcoAndOpen(weakController, url, context, shown);
		return true;
	}
	return false;
}

bool IsWebUrl(const QUrl &url) {
	const auto scheme = url.scheme().toLower();
	return (scheme == u"http"_q) || (scheme == u"https"_q);
}

bool IsUnsafeExternalUrl(const QString &url) {
	static const auto kBlocked = base::flat_set<QString>{
		u"file"_q,
		u"smb"_q,
		u"nfs"_q,
		u"afp"_q,
		u"cifs"_q,
		u"dav"_q,
		u"davs"_q,
		u"webdav"_q,
		u"search"_q,
		u"search-ms"_q,
		u"shell"_q,
		u"javascript"_q,
		u"vbscript"_q,
		u"jar"_q,
		u"jnlp"_q,
		u"jnlps"_q,
		u"mk"_q,
		u"its"_q,
		u"mhtml"_q,
		u"hcp"_q,
		u"res"_q,
	};
	const auto scheme = QUrl(url).scheme().toLower();
	return (scheme.size() < 2)
		|| kBlocked.contains(scheme)
		|| scheme.startsWith(u"ms-"_q);
}

} // namespace AyuUrlHandlers
