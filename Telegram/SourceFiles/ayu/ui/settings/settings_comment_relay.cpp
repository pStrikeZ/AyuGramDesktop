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
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/boxes/confirm_box.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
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

void BuildExcludedAccountsPicker(SectionBuilder &builder) {
	auto currentLabel = rpl::single(rpl::empty)
		| rpl::then(CommentRelay::ConfigUpdates())
		| rpl::map([=] {
			const auto cfg = CommentRelay::GetConfig();
			if (cfg.excludedUserIds.isEmpty()) {
				return tr::ayu_CommentRelayExcludedNone(tr::now);
			}
			return QString::number(cfg.excludedUserIds.size());
		});

	const auto controller = builder.controller();
	builder.addButton({
		.id = u"ayu/relay_excluded_accounts"_q,
		.title = tr::ayu_CommentRelayExcludedAccounts(),
		.st = &st::settingsButtonNoIcon,
		.label = std::move(currentLabel),
		.onClick = [=] {
			const auto choices = ListAccountChoices();
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(tr::ayu_CommentRelayExcludedAccounts());
				const auto cfg = CommentRelay::GetConfig();
				const auto selected = box->lifetime().make_state<QVector<uint64>>(
					cfg.excludedUserIds);
				for (const auto &choice : choices) {
					const auto checked = selected->contains(choice.userId);
					const auto cb = box->addRow(
						object_ptr<Ui::Checkbox>(
							box,
							choice.label,
							checked,
							st::defaultBoxCheckbox),
						style::margins(
							st::boxRowPadding.left(),
							st::defaultVerticalListSkip,
							st::boxRowPadding.right(),
							st::defaultVerticalListSkip));
					cb->checkedChanges(
					) | rpl::on_next([=](bool isChecked) {
						if (isChecked) {
							if (!selected->contains(choice.userId)) {
								selected->push_back(choice.userId);
							}
						} else {
							selected->removeAll(choice.userId);
						}
					}, cb->lifetime());
				}
				box->addButton(tr::lng_settings_save(), [=] {
					auto next = CommentRelay::GetConfig();
					next.excludedUserIds = *selected;
					CommentRelay::SetConfig(next);
					box->closeBox();
				});
				box->addButton(tr::lng_cancel(), [=] {
					box->closeBox();
				});
			}));
		},
	});
}

void BuildContent(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle(tr::ayu_CommentRelaySwitches());
	const auto addToggle = [&](
			const QString &id,
			rpl::producer<QString> title,
			bool initial,
			Fn<void(CommentRelay::Config &, bool)> setter) -> Ui::SettingsButton* {
		const auto btn = builder.addButton({
			.id = id,
			.title = std::move(title),
			.st = &st::settingsButtonNoIcon,
			.toggled = rpl::single(initial),
		});
		if (btn) {
			btn->toggledValue() | rpl::on_next([=](bool v) {
				auto cfg = CommentRelay::GetConfig();
				setter(cfg, v);
				CommentRelay::SetConfig(cfg);
			}, btn->lifetime());
		}
		return btn;
	};
	const auto curCfg = CommentRelay::GetConfig();
	addToggle(
		u"ayu/relay_enabled"_q,
		tr::ayu_CommentRelayEnable(),
		curCfg.enabled,
		[](CommentRelay::Config &c, bool v) { c.enabled = v; });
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
	const auto rightAlignBtn = addToggle(
		u"ayu/relay_right_align"_q,
		tr::ayu_CommentRelayRightAlign(),
		curCfg.rightAlignRelayed,
		[](CommentRelay::Config &c, bool v) { c.rightAlignRelayed = v; });
	const auto showNameBtn = addToggle(
		u"ayu/relay_show_alt_name"_q,
		tr::ayu_CommentRelayShowAltName(),
		curCfg.showAltNameInBubble,
		[](CommentRelay::Config &c, bool v) { c.showAltNameInBubble = v; });
	if (rightAlignBtn && showNameBtn) {
		showNameBtn->setDisabled(!curCfg.rightAlignRelayed);
		rightAlignBtn->toggledValue(
		) | rpl::on_next([=](bool enabled) {
			showNameBtn->setDisabled(!enabled);
		}, showNameBtn->lifetime());
	}

	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	builder.addSubsectionTitle(tr::ayu_CommentRelayAccounts());
	BuildExcludedAccountsPicker(builder);

	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	const auto controller = builder.controller();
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
