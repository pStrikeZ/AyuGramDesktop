#include "ayu/ui/settings/settings_comment_relay.h"

#include "ayu/features/comment_relay/comment_relay.h"
#include "ayu/ui/boxes/edit_mark_box.h"
#include "ayu/ui/settings/settings_main.h"
#include "ayu/ui/settings/settings_mod.h"
#include "boxes/abstract_box.h"
#include "core/application.h"
#include "data/data_user.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

namespace Settings {

using namespace Builder;

namespace {

struct AccountChoice {
	uint64 userId = 0;
	QString label;
};

std::vector<AccountChoice> ListAccountChoices() {
	std::vector<AccountChoice> out;
	out.push_back({ 0, tr::ayu_CommentRelayNotSelectedDisabled(tr::now) });
	for (const auto &[index, account] : Core::App().domain().accounts()) {
		if (const auto session = account->maybeSession()) {
			const auto self = session->user();
			const auto uid = session->userId().bare;
			const auto name = self->name();
			const auto uname = self->username();
			const auto label = uname.isEmpty()
				? u"%1 (ID:%2)"_q.arg(name).arg(uid)
				: u"%1 (@%2)"_q.arg(name, uname);
			out.push_back({ uid, label });
		}
	}
	return out;
}

QString AccountLabelFor(uint64 userId) {
	if (!userId) {
		return tr::ayu_CommentRelayNotSelected(tr::now);
	}
	for (const auto &c : ListAccountChoices()) {
		if (c.userId == userId) {
			return c.label;
		}
	}
	return tr::ayu_CommentRelayNotLoggedIn(
		tr::now,
		lt_item,
		QString::number(userId));
}

void BuildAccountPicker(
		SectionBuilder &builder,
		const QString &id,
		rpl::producer<QString> title,
		bool isMain) {
	auto currentLabel = rpl::single(rpl::empty)
		| rpl::then(CommentRelay::ConfigUpdates())
		| rpl::map([=] {
			const auto cfg = CommentRelay::GetConfig();
			return AccountLabelFor(isMain ? cfg.mainUserId : cfg.altUserId);
		});

	const auto controller = builder.controller();
	builder.addButton({
		.id = id,
		.title = rpl::duplicate(title),
		.st = &st::settingsButtonNoIcon,
		.label = std::move(currentLabel),
		.onClick = [=] {
			const auto choices = ListAccountChoices();
			std::vector<QString> labels;
			labels.reserve(choices.size());
			const auto cfg = CommentRelay::GetConfig();
			const auto cur = isMain ? cfg.mainUserId : cfg.altUserId;
			int initial = 0;
			for (int i = 0; i < int(choices.size()); ++i) {
				labels.push_back(choices[i].label);
				if (choices[i].userId == cur) {
					initial = i;
				}
			}
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				SingleChoiceBox(box, {
					.title = rpl::duplicate(title),
					.options = labels,
					.initialSelection = initial,
					.callback = [=](int idx) {
						if (idx < 0 || idx >= int(choices.size())) {
							return;
						}
						auto next = CommentRelay::GetConfig();
						if (isMain) {
							next.mainUserId = choices[idx].userId;
						} else {
							next.altUserId = choices[idx].userId;
						}
						CommentRelay::SetConfig(next);
					},
				});
			}));
		},
	});
}

void BuildContent(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle(tr::ayu_CommentRelayAccounts());
	BuildAccountPicker(builder, u"ayu/relay_main"_q, tr::ayu_CommentRelayMainAccount(), true);
	BuildAccountPicker(builder, u"ayu/relay_alt"_q, tr::ayu_CommentRelayAltAccount(), false);

	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	builder.addSubsectionTitle(tr::ayu_CommentRelaySwitches());
	const auto addToggle = [&](
			const QString &id,
			rpl::producer<QString> title,
			bool initial,
			Fn<void(CommentRelay::Config &, bool)> setter) {
		if (const auto btn = builder.addButton({
			.id = id,
			.title = std::move(title),
			.st = &st::settingsButtonNoIcon,
			.toggled = rpl::single(initial),
		})) {
			btn->toggledValue() | rpl::on_next([=](bool v) {
				auto cfg = CommentRelay::GetConfig();
				setter(cfg, v);
				CommentRelay::SetConfig(cfg);
			}, btn->lifetime());
		}
	};
	const auto curCfg = CommentRelay::GetConfig();
	addToggle(
		u"ayu/relay_enabled"_q,
		tr::ayu_CommentRelayEnable(),
		curCfg.enabled,
		[](CommentRelay::Config &c, bool v) { c.enabled = v; });
	addToggle(
		u"ayu/relay_auto_comments"_q,
		tr::ayu_CommentRelayAutoComments(),
		curCfg.autoComments,
		[](CommentRelay::Config &c, bool v) { c.autoComments = v; });
	addToggle(
		u"ayu/relay_only_join_to_send"_q,
		tr::ayu_CommentRelayOnlyJoinToSend(),
		curCfg.onlyJoinToSend,
		[](CommentRelay::Config &c, bool v) { c.onlyJoinToSend = v; });
	addToggle(
		u"ayu/relay_skip_admin"_q,
		tr::ayu_CommentRelaySkipAdmin(),
		curCfg.skipAdminGroups,
		[](CommentRelay::Config &c, bool v) { c.skipAdminGroups = v; });

	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	const auto controller = builder.controller();
	builder.addSubsectionTitle(tr::ayu_CommentRelayMarkSection());
	auto markLabel = rpl::single(rpl::empty)
		| rpl::then(CommentRelay::ConfigUpdates())
		| rpl::map([] {
			const auto mark = CommentRelay::GetConfig().relayMark;
			return mark.isEmpty()
				? tr::ayu_CommentRelayMarkHidden(tr::now)
				: mark;
		});
	builder.addButton({
		.id = u"ayu/relay_mark"_q,
		.title = tr::ayu_CommentRelayMarkButton(),
		.st = &st::settingsButtonNoIcon,
		.label = std::move(markLabel),
		.onClick = [=] {
			controller->show(Box<EditMarkBox>(
				tr::ayu_CommentRelayMarkPrompt(),
				CommentRelay::GetConfig().relayMark,
				u"↪"_q,
				[](const QString &value) {
					auto cfg = CommentRelay::GetConfig();
					cfg.relayMark = value;
					CommentRelay::SetConfig(cfg);
				}));
		},
	});

	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	builder.addSubsectionTitle(tr::ayu_CommentRelayStatusLogs());
	builder.addButton({
		.id = u"ayu/relay_logs"_q,
		.title = tr::ayu_CommentRelayViewLogs(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Ui::MakeInformBox(CommentRelay::ReadSimpleLogs(30)));
		},
	});
	builder.addSkip();
}

const auto kMeta = BuildHelper({
	.id = AyuCommentRelay::Id(),
	.parentId = AyuMod::Id(),
	.title = &tr::ayu_CategoryCommentRelay,
	.icon = &st::menuIconChatBubble,
}, [](SectionBuilder &builder) {
	BuildContent(builder);
});

} // namespace

rpl::producer<QString> AyuCommentRelay::title() {
	return tr::ayu_CategoryCommentRelay();
}

AyuCommentRelay::AyuCommentRelay(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void AyuCommentRelay::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type AyuCommentRelayId() {
	return AyuCommentRelay::Id();
}

} // namespace Settings
