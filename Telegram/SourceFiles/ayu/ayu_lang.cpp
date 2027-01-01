// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ayu_lang.h"

#include "ayu/ayu_settings.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "lang/lang_instance.h"
#include "storage/localstorage.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

namespace {

constexpr auto kNotFoundStatusCode = 404;

constexpr auto kPostfixes = {
	"zero",
	"one",
	"two",
	"few",
	"many",
	"other"
};

// hard-coded languages
[[nodiscard]] QString MapLangId(const QString &id) {
	static const auto mapping = std::map<QString, QString>{
		{ u"pt-br"_q, u"pt"_q },
		{ u"zh-hans-beta"_q, u"zh-hans"_q },
		{ u"zh-hant-beta"_q, u"zh-hant"_q },
		{ u"zh-hans-raw"_q, u"zh-hans"_q },
		{ u"zh-hant-raw"_q, u"zh-hant"_q },
	};
	const auto i = mapping.find(id);
	return (i != mapping.end()) ? i->second : id;
}

} // namespace

AyuLanguage *AyuLanguage::instance = nullptr;

AyuLanguage::AyuLanguage() {
	Lang::GetInstance().idChanges(
	) | rpl::on_next([=] {
		reloadLanguage();
	}, _lifetime);
}

void AyuLanguage::init() {
	if (!instance) {
		instance = new AyuLanguage;
	}
	instance->loadCachedLanguage();
}

AyuLanguage *AyuLanguage::currentInstance() {
	return instance;
}

void AyuLanguage::reloadLanguage() {
	if (const auto reply = base::take(_chkReply)) {
		reply->abort();
	}
	_needFallback = false;
	loadCachedLanguage();
	applyBuiltinTranslations();
	Lang::GetInstance().notifyUpdated();
	fetchLanguage(Lang::GetInstance().id(), Lang::GetInstance().baseId());
}

QString AyuLanguage::getCacheDir() const {
	return cWorkingDir() + u"tdata/ayu/languages/"_q;
}

QString AyuLanguage::getCachePath(const QString &langId) const {
	return getCacheDir() + langId + u".json"_q;
}

void AyuLanguage::loadCachedLanguage() {
	const auto langPackId = Lang::GetInstance().id();
	const auto langPackBaseId = Lang::GetInstance().baseId();
	auto finalLangPackId = MapLangId(langPackId);

	if (finalLangPackId.isEmpty()) {
		finalLangPackId = langPackBaseId;
	}
	if (finalLangPackId.isEmpty()) {
		return;
	}

	const auto cachePath = getCachePath(finalLangPackId);
	auto file = QFile(cachePath);
	if (!file.exists()) {
		const auto basePath = getCachePath(langPackBaseId);
		if (!QFile::exists(basePath)) {
			return;
		}
		file.setFileName(basePath);
	}

	if (file.open(QIODevice::ReadOnly)) {
		const auto data = file.readAll();
		file.close();

		auto error = QJsonParseError();
		const auto doc = QJsonDocument::fromJson(data, &error);
		if (error.error == QJsonParseError::NoError) {
			LOG(("Loading cached AyuGram language: %1").arg(finalLangPackId));
			applyLanguageJson(doc);
		}
	}
	applyBuiltinTranslations();
}

void AyuLanguage::applyBuiltinTranslations() {
	const auto langId = MapLangId(Lang::GetInstance().id());
	const auto baseId = MapLangId(Lang::GetInstance().baseId());
	const auto isZhHans = langId.startsWith(u"zh-hans"_q)
		|| langId == u"zh-cn"_q
		|| (langId.isEmpty() && baseId.startsWith(u"zh-hans"_q));
	const auto isZhHant = !isZhHans && (langId.startsWith(u"zh-hant"_q)
		|| langId == u"zh-tw"_q
		|| langId == u"zh-hk"_q
		|| (langId.isEmpty() && baseId.startsWith(u"zh-hant"_q)));
	if (!isZhHans && !isZhHant) {
		return;
	}
	const auto apply = [&](const char *key, const char *zhHans, const char *zhHant) {
		const auto k = QByteArray(key);
		Lang::GetInstance().resetValue(k);
		Lang::GetInstance().applyValue(k, QByteArray(isZhHans ? zhHans : zhHant));
	};
	apply("ayu_FiltersSkipSharedWhenCanDelete",
		"有删消息权限时忽略全局正则",
		"有刪訊息權限時忽略全域正則");
	apply("ayu_CategoryCommentRelay", "账号代发", "帳號代發");
	apply("ayu_CommentRelayAccounts", "账号配置", "帳號設定");
	apply("ayu_CommentRelayMainAccount", "大号", "主帳號");
	apply("ayu_CommentRelayAltAccount", "代发小号", "代發副帳號");
	apply("ayu_CommentRelayNotSelected", "未选择", "未選擇");
	apply("ayu_CommentRelayNotSelectedDisabled", "未选择（禁用）", "未選擇（停用）");
	apply("ayu_CommentRelayNotLoggedIn", "ID:{item}（未登录）", "ID:{item}（未登入）");
	apply("ayu_CommentRelaySameAccountError", "大号与小号不能相同。", "主帳號與副帳號不能相同。");
	apply("ayu_CommentRelaySwitches", "中转开关", "中轉開關");
	apply("ayu_CommentRelayEnable", "启用账号代发", "啟用帳號代發");
	apply("ayu_CommentRelayAutoComments", "自动覆盖公开频道评论区", "自動覆蓋公開頻道評論區");
	apply("ayu_CommentRelayOnlyJoinToSend", "仅需入群才能评论时代发", "僅需入群才能評論時代發");
	apply("ayu_CommentRelaySkipAdmin", "群主 / 管理员群自动避让", "群主 / 管理員群自動避讓");
	apply("ayu_CommentRelayRightAlign", "代发消息统一靠右", "代發訊息統一靠右");
	apply("ayu_CommentRelayShowAltName", "靠右消息顶部显示发件名", "靠右訊息頂部顯示發件名");
	apply("ayu_CommentRelayAggregateReplies", "聚合所有账号的 Replies（当前账号已加入频道）", "聚合所有帳號的 Replies（目前帳號已加入頻道）");
	apply("ayu_CommentRelayCurrentAccount", "当前账号", "目前帳號");
	apply("ayu_CommentRelayExcludedAccounts", "排除的账号", "排除的帳號");
	apply("ayu_CommentRelayExcludedNone", "无", "無");
	apply("ayu_CommentRelayJoinConfirm", "确定使用 {user} 加入 {chat} 吗？", "確定使用 {user} 加入 {chat} 嗎？");
	apply("ayu_CommentRelayApplyJoinConfirm", "确定使用 {user} 申请加入 {chat} 吗？", "確定使用 {user} 申請加入 {chat} 嗎？");
	apply("ayu_CommentRelayMarkSection", "代发标识", "代發標記");
	apply("ayu_CommentRelayMarkButton", "代发消息标识文本", "代發訊息標記文字");
	apply("ayu_CommentRelayMarkPrompt", "代发消息标识文本（留空则隐藏）", "代發訊息標記文字（留空則隱藏）");
	apply("ayu_CommentRelayMarkHidden", "已隐藏", "已隱藏");
	apply("ayu_CommentRelayStatusLogs", "状态与日志", "狀態與日誌");
	apply("ayu_CommentRelayViewLogs", "查看最近简化日志", "檢視最近簡化日誌");
	apply("ayu_CommentRelayPlaceholder", "代发消息...", "代發訊息...");
	apply("ayu_CommentRelayPlaceholderAnonymous", "匿名代发消息...", "匿名代發訊息...");
	apply("ayu_CommentRelayJoinAsAlt", "使用小号加入讨论群", "使用副帳號加入討論群");
	apply("ayu_CommentRelayApplyToJoinAsAlt", "使用小号申请加入讨论群", "使用副帳號申請加入討論群");
	apply("ayu_CommentRelayErrSlowmode", "当前聊天慢速模式，请等待 {seconds} 秒 ({code})", "目前聊天慢速模式，請等待 {seconds} 秒 ({code})");
	apply("ayu_CommentRelayErrFlood", "代发账号请求频繁，请等待 {seconds} 秒 ({code})", "代發帳號請求頻繁，請等待 {seconds} 秒 ({code})");
	apply("ayu_CommentRelayErrBanned", "代发账号已被该群组封禁 ({code})", "代發帳號已被該群組封鎖 ({code})");
	apply("ayu_CommentRelayErrJoinRequired", "该群组要求先加群才能发言 ({code})", "該群組要求先加群才能發言 ({code})");
	apply("ayu_CommentRelayErrJoinRequest", "该群组需要管理员审批入群 ({code})", "該群組需要管理員審批入群 ({code})");
	apply("ayu_CommentRelayErrForum", "话题群需先加群才能发言", "話題群需先加群才能發言");
	apply("ayu_CommentRelayErrPrivate", "私有群组需先加入 (CHANNEL_PRIVATE)", "私有群組需先加入 (CHANNEL_PRIVATE)");
	apply("ayu_CommentRelayErrNotFound", "未找到群组或评论区已关闭 ({code})", "未找到群組或評論區已關閉 ({code})");
	apply("ayu_CommentRelayErrGeneric", "代发失败 ({code})", "代發失敗 ({code})");
	apply("ayu_CommentRelayErrSessionUnavailable", "代发账号会话不可用", "代發帳號工作階段不可用");
	apply("ayu_CommentRelayErrScheduledUnsupported", "暂不支持代发定时消息", "暫不支援代發排程訊息");
	apply("ayu_CommentRelayErrPaidUnsupported", "暂不支持代发付费消息", "暫不支援代發付費訊息");
	apply("ayu_CommentRelayErrMediaPrepareFailed", "无法准备待发送的媒体文件", "無法準備待傳送的媒體檔案");
	apply("ayu_CommentRelayErrMediaUnavailable", "媒体不可用", "媒體不可用");
	apply("ayu_CommentRelayErrTempFileFailed", "无法创建临时文件", "無法建立暫存檔案");
	apply("ayu_CommentRelayErrMediaDownloadFailed", "媒体下载失败", "媒體下載失敗");
	apply("ayu_CommentRelayErrPhotoNotLoaded", "图片尚未加载完成", "圖片尚未載入完成");
	apply("ayu_CommentRelayErrEditFailed", "编辑失败 ({code})", "編輯失敗 ({code})");
	apply("ayu_CommentRelayErrDeleteFailed", "删除失败 ({code})", "刪除失敗 ({code})");
	apply("ayu_CommentRelayNoLogs", "暂无日志", "暫無日誌");
	apply("ayu_EnableUnreadIndicators", "开启未读角标", "開啟未讀角標");
	apply("ayu_DisableUnreadIndicators", "关闭未读角标", "關閉未讀角標");
	apply("ayu_CategoryMod", "pStrikeZ Mod", "pStrikeZ Mod");
	apply("ayu_ModFixEmbedPlus", "FixEmbed 增强", "FixEmbed 增強");
	apply("ayu_ModCollapseTopBarActions", "聊天顶部栏按钮全部折叠到三个点菜单", "聊天頂部列按鈕全部摺疊到三個點選單");
	apply("ayu_ModMenuGroupNavigation", "浏览与信息", "瀏覽與資訊");
	apply("ayu_ModMenuGroupManage", "管理与工具", "管理與工具");
	apply("ayu_ModMenuGroupCreate", "发布与动态", "發布與動態");
	apply("ayu_ModMenuGroupCleanup", "清理与操作", "清理與操作");
	apply("ayu_ModComposeBarLayout", "输入栏布局", "輸入列佈局");
	apply("ayu_ModComposeBarEnable", "启用自定义输入栏布局", "啟用自訂輸入列佈局");
	apply("ayu_ModComposeBarHideSendWhenEmpty", "空输入时隐藏发送按钮", "空輸入時隱藏傳送按鈕");
	apply("ayu_ModComposeBarSendAsInSendSlot", "空输入时在发送按钮位置显示“以此身份发送”", "空輸入時在傳送按鈕位置顯示「以此身分傳送」");
	apply("ayu_ModComposeBarAbout",
		"将按钮拖到「文本输入框」上方放在左侧、下方放在右侧、拖到「已隐藏」下方禁用。将动态按钮放在靠近「文本输入框」的内侧可避免固定按钮跳动。AI 编辑器仍由原开关单独控制。",
		"將按鈕拖到「文字輸入框」上方放在左側、下方放在右側、拖到「已隱藏」下方停用。將動態按鈕放在靠近「文字輸入框」的內側可避免固定按鈕跳動。AI 編輯器仍由原開關單獨控制。");
	apply("ayu_ModComposeBarAnchorField", "── 文本输入框 ──", "── 文字輸入框 ──");
	apply("ayu_ModComposeBarAnchorHidden", "── 已隐藏 ──", "── 已隱藏 ──");
	apply("ayu_ModComposeBarItemAttach", "附件", "附件");
	apply("ayu_ModComposeBarItemSendAs", "发件身份（动态）", "發件身份（動態）");
	apply("ayu_ModComposeBarItemEmoji", "表情 / 贴纸 / GIF", "表情 / 貼圖 / GIF");
	apply("ayu_ModComposeBarItemSend", "发送", "傳送");
	apply("ayu_ModComposeBarItemSendAndSendAs", "发送 / 发件身份（动态）", "傳送 / 發件身份（動態）");
	apply("ayu_ModComposeBarItemVoice", "语音 / 圆形视频（动态）", "語音 / 圓形影片（動態）");
	apply("ayu_ModComposeBarItemCommands", "Bot 命令（动态）", "Bot 指令（動態）");
	apply("ayu_ModComposeBarItemScheduled", "定时消息（动态）", "定時訊息（動態）");
	apply("ayu_ModComposeBarItemSilent", "静默发送（动态）", "靜默傳送（動態）");
	apply("ayu_ModComposeBarItemTtl", "自动销毁（动态）", "自動銷毀（動態）");
	apply("ayu_ModComposeBarItemGift", "发送礼物（动态）", "贈送禮物（動態）");
	apply("ayu_ModComposeBarReset", "恢复默认布局", "恢復預設佈局");
	apply("ayu_ModTwitterFixupxIv", "X / Twitter / Bluesky 走 FxEmbed 即时预览", "X / Twitter / Bluesky 走 FxEmbed 即時預覽");
	apply("ayu_ModFxEmbedTwitterDomain", "X / Twitter 实例域名（i. 格式）", "X / Twitter 實例網域（i. 格式）");
	apply("ayu_ModFxEmbedBlueskyIv", "启用 Bluesky 即时预览", "啟用 Bluesky 即時預覽");
	apply("ayu_ModFxEmbedBlueskyDomain", "Bluesky 实例域名（i. 格式）", "Bluesky 實例網域（i. 格式）");
	apply("ayu_ModFxEmbedTranslateLang", "翻译目标语言", "翻譯目標語言");
	apply("ayu_ModFxEmbedTranslateOff", "关闭", "關閉");
	apply("ayu_ModFxEmbedTranslatePlaceholder", "2 位语言码（如 zh、en、ja，留空关闭）", "2 位語言碼（如 zh、en、ja，留空關閉）");
	apply("ayu_ModFxEmbedResolveTco", "还原 t.co 短链", "還原 t.co 短鏈");
	apply("ayu_ModFxEmbedDomainPlaceholder", "例如 i.fixupx.com（留空恢复默认）", "例如 i.fixupx.com（留空恢復預設）");
	apply("ayu_ModFxEmbedResolvingTco", "正在解析 t.co 短链...", "正在解析 t.co 短鏈...");
	apply("ayu_ModFxEmbedIvFailTitle", "即时预览加载失败", "即時預覽載入失敗");
	apply("ayu_ModFxEmbedIvFailText",
		"无法通过 FxEmbed 即时预览加载此链接（可能受弱网或实例异常影响）。\n为避免污染源站时间线，不会自动跳转到浏览器。\n\n{link}",
		"無法透過 FxEmbed 即時預覽載入此連結（可能受弱網或實例異常影響）。\n為避免污染源站時間線，不會自動跳轉到瀏覽器。\n\n{link}");
	apply("ayu_ModFxEmbedIvRetry", "重试", "重試");
	apply("ayu_ModFxEmbedIvOpenOrigin", "打开源站", "開啟源站");
	apply("ayu_ModCustomFontFiles", "自定义字体文件", "自訂字體檔案");
	apply("ayu_ModCustomFontFilesAbout",
		"按顺序加载并依次回退：第一个字体作为主界面字体，缺字自动回退到后续字体。修改后需重启生效。",
		"按順序載入並依序回退：第一個字體作為主介面字體，缺字自動回退到後續字體。修改後需重新啟動生效。");
	apply("ayu_ModCustomFontFilesEmpty", "未添加自定义字体文件。", "未新增自訂字體檔案。");
	apply("ayu_ModCustomFontFilesAdd", "添加字体文件...", "新增字體檔案...");
	apply("ayu_ModCustomFontFilesAddSystem", "浏览系统字体目录...", "瀏覽系統字體目錄...");
	apply("ayu_ModCustomFontFilesAddPath", "通过路径添加...", "透過路徑新增...");
	apply("ayu_ModCustomFontFilesAddOpenSans", "添加内置 Open Sans", "新增內建 Open Sans");
	apply("ayu_ModCustomFontFilesBuiltIn", "内置", "內建");
	apply("ayu_ModCustomFontFilesPathPlaceholder", "粘贴字体文件路径（每行一个，支持带引号）", "貼上字體檔案路徑（每行一個，支援帶引號）");
	apply("ayu_ModCustomFontFilesMoveUp", "上移", "上移");
	apply("ayu_ModCustomFontFilesMoveDown", "下移", "下移");
	apply("ayu_ModCustomFontFilesRemove", "移除", "移除");
	apply("ayu_ModCustomFontFilesClear", "清空", "清空");
	apply("ayu_ModCustomFontFilesMissing", "文件缺失或无效", "檔案缺失或無效");
	apply("ayu_ModCustomFontFilesCount", "{item} 个文件", "{item} 個檔案");
	apply("ayu_ModCustomFontFilesRestart", "立即重启", "立即重新啟動");
	apply("ayu_ModCustomFontWeightRegular", "设置常规字重（VF wght）", "設定常規字重（VF wght）");
	apply("ayu_ModCustomFontWeightBold", "设置粗体字重（VF wght）", "設定粗體字重（VF wght）");
	apply("ayu_ModCustomFontWeightAuto", "自动", "自動");
	apply("ayu_ModCustomFontRoleBoth", "作用于标准 + 粗体", "作用於標準 + 粗體");
	apply("ayu_ModCustomFontRoleRegular", "仅标准字形", "僅標準字形");
	apply("ayu_ModCustomFontRoleBold", "仅粗体字形", "僅粗體字形");
	apply("ayu_ModCustomFontSyntheticBold", "伪粗体合成（单文件静态字体）", "偽粗體合成（單檔靜態字體）");
	apply("ayu_ModCustomFontSyntheticBoldShort", "伪粗体", "偽粗體");
	apply("ayu_ModUpdaterAutoCheck", "自动检查 GitHub 更新", "自動檢查 GitHub 更新");
	apply("ayu_ModUpdaterCheckNow", "检查更新（GitHub）", "檢查更新（GitHub）");
	apply("ayu_ModUpdaterStatusChecking", "检查中...", "檢查中...");
	apply("ayu_ModUpdaterStatusUpToDate", "已是最新", "已是最新");
	apply("ayu_ModUpdaterStatusDownloading", "下载中...", "下載中...");
	apply("ayu_ModUpdaterStatusApplying", "正在安装...", "正在安裝...");
	apply("ayu_ModUpdaterStatusFailed", "检查失败", "檢查失敗");
	apply("ayu_ModUpdaterUpToDate", "当前已是最新版本。", "目前已是最新版本。");
	apply("ayu_ModUpdaterNoRelease", "暂无已发布的 GitHub Release。", "暫無已發佈的 GitHub Release。");
	apply("ayu_ModUpdaterAvailableTitle", "发现新版本", "發現新版本");
	apply("ayu_ModUpdaterVersionLine", "新版本：{version}", "新版本：{version}");
	apply("ayu_ModUpdaterPublishedLine", "发布时间：{time}", "發佈時間：{time}");
	apply("ayu_ModUpdaterCurrentBuildLine", "当前构建：{time}", "目前建置：{time}");
	apply("ayu_ModUpdaterPackageLine", "安装包：{file}", "安裝包：{file}");
	apply("ayu_ModUpdaterFlatpakHint", "当前为 Flatpak 版本，如已添加 GitHub Pages 源，可直接运行 flatpak update 更新。", "目前為 Flatpak 版本，如已加入 GitHub Pages 來源，可直接執行 flatpak update 更新。");
	apply("ayu_ModUpdaterUpdateNow", "立即更新", "立即更新");
	apply("ayu_ModUpdaterOpenRelease", "打开发布页", "開啟發佈頁");
	apply("ayu_ModUpdaterIgnore", "忽略此版本", "忽略此版本");
	apply("ayu_ModUpdaterDownloadingTitle", "正在更新 AyuGram", "正在更新 AyuGram");
	apply("ayu_ModUpdaterPreparing", "正在准备下载...", "正在準備下載...");
	apply("ayu_ModUpdaterDownloadingProgress", "正在下载更新：{ready}", "正在下載更新：{ready}");
	apply("ayu_ModUpdaterDownloadingSimple", "正在下载更新：{ready}", "正在下載更新：{ready}");
	apply("ayu_ModUpdaterApplying", "正在解压并替换文件，完成后将自动重启...", "正在解壓並取代檔案，完成後將自動重啟...");
	apply("ayu_ModUpdaterFailed", "更新失败：{error}", "更新失敗：{error}");
	apply("ayu_LoadingInstantView", "正在加载即时预览...", "正在載入即時預覽...");
	apply("ayu_CategoryScheduledRead", "定时清未读", "定時清未讀");
	apply("ayu_ScheduledReadRulesTitle", "当前账号规则", "目前帳號規則");
	apply("ayu_ScheduledReadEmpty", "当前账号暂未配置规则。", "目前帳號尚未設定規則。");
	apply("ayu_ScheduledReadAddRule", "添加规则", "新增規則");
	apply("ayu_ScheduledReadEditRule", "编辑规则", "編輯規則");
	apply("ayu_ScheduledReadRuleEnabled", "启用规则", "啟用規則");
	apply("ayu_ScheduledReadTriggerMode", "触发方式", "觸發方式");
	apply("ayu_ScheduledReadTriggerInterval", "固定间隔", "固定間隔");
	apply("ayu_ScheduledReadTriggerWeekly", "按周定点", "按週定點");
	apply("ayu_ScheduledReadTriggerStartup", "启动时", "啟動時");
	apply("ayu_ScheduledReadIntervalPlaceholder", "间隔分钟数（如 60）", "間隔分鐘數（如 60）");
	apply("ayu_ScheduledReadIntervalSummary", "每 {item} 分钟", "每 {item} 分鐘");
	apply("ayu_ScheduledReadTimesPlaceholder", "触发时间 HH:mm（如 09:00, 23:00）", "觸發時間 HH:mm（如 09:00, 23:00）");
	apply("ayu_ScheduledReadScopeMode", "清理范围", "清理範圍");
	apply("ayu_ScheduledReadScopeAll", "全部聊天", "全部聊天");
	apply("ayu_ScheduledReadScopeFolders", "指定文件夹", "指定資料夾");
	apply("ayu_ScheduledReadScopeFoldersCount", "{item} 个文件夹", "{item} 個資料夾");
	apply("ayu_ScheduledReadIncludeArchived", "包含已归档", "包含已封存");
	apply("ayu_ScheduledReadArchivedShort", "归档", "封存");
	apply("ayu_ScheduledReadNoFolders", "当前账号没有自定义文件夹。", "目前帳號沒有自訂資料夾。");
	apply("ayu_ScheduledReadRunAllNow", "立即执行已启用规则", "立即執行已啟用規則");
	apply("ayu_ScheduledReadDoneToast", "已执行未读清理。", "已執行未讀清理。");
	apply("ayu_ScheduledReadInvalidWeekly", "请至少选择一个星期和一个 HH:mm 时间点。", "請至少選擇一個星期與一個 HH:mm 時間點。");
	apply("ayu_ScheduledReadSelectFolder", "请至少选择一个文件夹或开启包含已归档。", "請至少選擇一個資料夾或開啟包含已封存。");
	apply("ayu_ScheduledReadEveryDay", "每天", "每天");
	apply("ayu_ScheduledReadWeekdays", "工作日", "工作日");
	apply("ayu_ScheduledReadWeekends", "周末", "週末");
	apply("ayu_ScheduledReadMon", "周一", "週一");
	apply("ayu_ScheduledReadTue", "周二", "週二");
	apply("ayu_ScheduledReadWed", "周三", "週三");
	apply("ayu_ScheduledReadThu", "周四", "週四");
	apply("ayu_ScheduledReadFri", "周五", "週五");
	apply("ayu_ScheduledReadSat", "周六", "週六");
	apply("ayu_ScheduledReadSun", "周日", "週日");
}

void AyuLanguage::saveCachedLanguage(
		const QByteArray &json,
		const QString &langId) {
	const auto cacheDir = getCacheDir();
	QDir().mkpath(cacheDir);

	const auto cachePath = getCachePath(langId);
	auto file = QFile(cachePath);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(json);
		file.close();
		LOG(("Cached AyuGram language: %1").arg(langId));
	}
}

void AyuLanguage::fetchLanguage(const QString &id, const QString &baseId) {
	if (AyuSettings::getInstance().reduceNetworkActivity()) {
		return;
	}
	const auto finalLangPackId = MapLangId(id);
	_currentLangId = finalLangPackId.isEmpty() ? baseId : finalLangPackId;

	const auto &proxySettings = Core::App().settings().proxy();
	auto networkProxy = QNetworkProxy(QNetworkProxy::DefaultProxy);
	if (proxySettings.isEnabled()) {
		const auto proxy = proxySettings.selected();
		if (proxy.type == MTP::ProxyData::Type::Socks5
			|| proxy.type == MTP::ProxyData::Type::Http) {
			networkProxy = ToNetworkProxy(ToDirectIpProxy(proxy));
		}
	}
	_networkManager.setProxy(networkProxy);

	// using `jsdelivr` since China (...and maybe other?) users have some problems with GitHub
	// https://crowdin.com/project/ayugram/discussions/6
	const auto requestId = _needFallback ? baseId : finalLangPackId;
	const auto url = QUrl(
		u"https://cdn.jsdelivr.net/gh/AyuGram/Languages@l10n_main/values/langs/%1/Shared.json"_q.arg(
			requestId));
	const auto reply = _networkManager.get(QNetworkRequest(url));
	_chkReply = reply;
	connect(reply, &QNetworkReply::finished, this, [=] {
		reply->deleteLater();
		if (_chkReply != reply) {
			return;
		}
		_chkReply = nullptr;
		fetchFinished(reply);
	});
}

void AyuLanguage::fetchFinished(not_null<QNetworkReply*> reply) {
	const auto langPackBaseId = Lang::GetInstance().baseId();
	const auto langPackId = Lang::GetInstance().id();
	const auto statusCode = reply->attribute(
		QNetworkRequest::HttpStatusCodeAttribute).toInt();

	if (statusCode == kNotFoundStatusCode
		&& !langPackId.isEmpty()
		&& !langPackBaseId.isEmpty()
		&& !_needFallback) {
		LOG(("AyuGram Language not found! Fallback to main language: %1...")
			.arg(langPackBaseId));
		_needFallback = true;
		fetchLanguage(QString(), langPackBaseId);
		return;
	} else if (reply->error() != QNetworkReply::NoError) {
		LOG(("AyuGram Language network error: %1").arg(reply->error()));
		return;
	}

	const auto result = reply->readAll().trimmed();
	auto error = QJsonParseError();
	const auto doc = QJsonDocument::fromJson(result, &error);
	if (error.error == QJsonParseError::NoError) {
		saveCachedLanguage(result, _currentLangId);
		applyLanguageJson(doc);
		applyBuiltinTranslations();
		Lang::GetInstance().notifyUpdated();
	} else {
		LOG(("Incorrect language JSON File."));
	}
}

void AyuLanguage::applyLanguageJson(const QJsonDocument &doc) {
	const auto json = doc.object();
	const auto pcSuffix = u"_PC"_q;
	for (const auto &brokenKey : json.keys()) {
		auto key = u"ayu_"_q + brokenKey;
		auto val = json.value(brokenKey).toString().replace(
			u"&amp;"_q,
			u"&"_q);

		if (key.endsWith(u"_Android"_q)) {
			continue;
		}

		for (const auto postfix : kPostfixes) {
			const auto suffix = u"_"_q + postfix;
			if (key.endsWith(suffix)) {
				key.chop(suffix.size());
				key += u"#"_q + postfix;
				break;
			}
		}

		if (key.endsWith(pcSuffix)) {
			key.chop(pcSuffix.size());
		}

		const auto hasD1 = val.contains(u"%1$d"_q);
		const auto hasD2 = val.contains(u"%2$d"_q);
		const auto hasS1 = val.contains(u"%1$s"_q);
		const auto hasS2 = val.contains(u"%2$s"_q);
		if (hasD1 && !hasD2) {
			val.replace(u"%1$d"_q, u"{count}"_q);
		} else if (hasD1 && hasD2) {
			val.replace(u"%1$d"_q, u"{count1}"_q);
			val.replace(u"%2$d"_q, u"{count2}"_q);
		} else if (hasS1 && !hasS2) {
			val.replace(u"%1$s"_q, u"{item}"_q);
		} else if (hasS1 && hasS2) {
			val.replace(u"%1$s"_q, u"{item1}"_q);
			val.replace(u"%2$s"_q, u"{item2}"_q);
		}

		Lang::GetInstance().resetValue(key.toUtf8());
		Lang::GetInstance().applyValue(key.toUtf8(), val.toUtf8());
	}
	Lang::GetInstance().updatePluralRules();
}
