// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "base/qthelp_regex.h"
#include "iv/iv_instance.h"
#include "window/window_session_controller.h"

#include <QtCore/QUrl>

namespace AyuUrlHandlers {

using Match = qthelp::RegularExpressionMatch;

bool ResolveUser(
	Window::SessionController *controller,
	const Match &match,
	const QVariant &context);

bool ResolveChat(
	Window::SessionController *controller,
	const Match &match,
	const QVariant &context);

bool HandleAyu(
	Window::SessionController *controller,
	const Match &match,
	const QVariant &context);

bool HandleSupport(
	Window::SessionController *controller,
	const Match &match,
	const QVariant &context);

bool HandleAyuSettings(
	Window::SessionController *controller,
	const Match &match,
	const QVariant &context);

[[nodiscard]] bool TryHandleSpotify(const QString &url);
[[nodiscard]] QString RewriteTwitterToFixupx(const QString &url);
[[nodiscard]] bool IsTcoShortUrl(const QString &url);
[[nodiscard]] bool ShouldOpenWithFxEmbedIv(const QString &url);
bool TryOpenFxEmbedIv(
	not_null<Window::SessionController*> controller,
	const QString &url,
	const QVariant &context,
	Iv::Instance::ShownCallback shown = {});

[[nodiscard]] bool IsWebUrl(const QUrl &url);
[[nodiscard]] bool IsUnsafeExternalUrl(const QString &url);

} // namespace AyuUrlHandlers
