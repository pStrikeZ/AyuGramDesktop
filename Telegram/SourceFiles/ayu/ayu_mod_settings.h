#pragma once

#include <QtCore/QString>
#include <utility>
#include <vector>

#include "rpl/producer.h"

namespace AyuModSettings {

[[nodiscard]] bool TwitterFixupxIv();
void SetTwitterFixupxIv(bool enabled);

[[nodiscard]] QString FxEmbedTwitterDomain();
void SetFxEmbedTwitterDomain(const QString &domain);

[[nodiscard]] bool FxEmbedBlueskyIv();
void SetFxEmbedBlueskyIv(bool enabled);

[[nodiscard]] QString FxEmbedBlueskyDomain();
void SetFxEmbedBlueskyDomain(const QString &domain);

[[nodiscard]] QString FxEmbedTranslateLang();
void SetFxEmbedTranslateLang(const QString &lang);

[[nodiscard]] bool FxEmbedResolveTco();
void SetFxEmbedResolveTco(bool enabled);

[[nodiscard]] rpl::producer<> FxEmbedSettingsChanges();

[[nodiscard]] bool CollapseTopBarActions();
void SetCollapseTopBarActions(bool enabled);
[[nodiscard]] rpl::producer<bool> CollapseTopBarActionsChanges();

[[nodiscard]] bool ComposeBarCustomLayout();
void SetComposeBarCustomLayout(bool enabled);
[[nodiscard]] bool ComposeBarHideSendWhenEmpty();
void SetComposeBarHideSendWhenEmpty(bool enabled);
[[nodiscard]] bool ComposeBarSendAsInSendSlot();
void SetComposeBarSendAsInSendSlot(bool enabled);
[[nodiscard]] std::vector<QString> ComposeBarOrder();
void SetComposeBarOrder(std::vector<QString> order);
void ResetComposeBarOrder();
[[nodiscard]] rpl::producer<> ComposeBarLayoutChanges();

[[nodiscard]] std::vector<QString> CustomFontFiles();
void SetCustomFontFiles(std::vector<QString> files);
[[nodiscard]] rpl::producer<> CustomFontFilesChanges();
[[nodiscard]] QString ApplyCustomFontFiles();
[[nodiscard]] QString InspectCustomFontFile(const QString &path);

[[nodiscard]] std::pair<int, int> CustomFontFileWeight(const QString &path);
void SetCustomFontFileWeight(const QString &path, int regularWeight, int boldWeight);

enum class CustomFontRole {
	Both = 0,
	RegularOnly = 1,
	BoldOnly = 2,
};

[[nodiscard]] CustomFontRole CustomFontFileRole(const QString &path);
void SetCustomFontFileRole(const QString &path, CustomFontRole role);
[[nodiscard]] bool CustomFontFileSyntheticBold(const QString &path);
void SetCustomFontFileSyntheticBold(const QString &path, bool enabled);

[[nodiscard]] bool GithubAutoCheckUpdates();
void SetGithubAutoCheckUpdates(bool enabled);
[[nodiscard]] QString GithubUpdateIgnoredTag();
void SetGithubUpdateIgnoredTag(const QString &tag);
[[nodiscard]] QString GithubUpdateEtag();
void SetGithubUpdateEtag(const QString &etag);

} // namespace AyuModSettings
