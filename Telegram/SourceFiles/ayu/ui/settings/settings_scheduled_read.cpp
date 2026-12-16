#include "ayu/ui/settings/settings_scheduled_read.h"

#include "ayu/ayu_settings.h"
#include "ayu/features/scheduled_read/scheduled_read.h"
#include "ayu/ui/settings/settings_main.h"
#include "ayu/ui/settings/settings_mod.h"
#include "ayu/utils/telegram_helpers.h"
#include "boxes/abstract_box.h"
#include "data/data_chat_filters.h"
#include "data/data_session.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

namespace Settings {

using namespace Builder;

namespace {

QString DayShortName(int index) {
	switch (index) {
	case 0: return tr::ayu_ScheduledReadMon(tr::now);
	case 1: return tr::ayu_ScheduledReadTue(tr::now);
	case 2: return tr::ayu_ScheduledReadWed(tr::now);
	case 3: return tr::ayu_ScheduledReadThu(tr::now);
	case 4: return tr::ayu_ScheduledReadFri(tr::now);
	case 5: return tr::ayu_ScheduledReadSat(tr::now);
	case 6: return tr::ayu_ScheduledReadSun(tr::now);
	}
	return QString();
}

QString FormatDaysSummary(uint8 mask) {
	if (mask == 0x7F) {
		return tr::ayu_ScheduledReadEveryDay(tr::now);
	}
	if (mask == 0x1F) {
		return tr::ayu_ScheduledReadWeekdays(tr::now);
	}
	if (mask == 0x60) {
		return tr::ayu_ScheduledReadWeekends(tr::now);
	}
	QStringList parts;
	for (int i = 0; i < 7; ++i) {
		if (mask & (1u << i)) {
			parts.push_back(DayShortName(i));
		}
	}
	return parts.isEmpty() ? u"-"_q : parts.join(u"/"_q);
}

QString FormatTriggerTitle(const ScheduledRead::Rule &rule) {
	switch (rule.trigger) {
	case ScheduledRead::TriggerType::OnStartup:
		return tr::ayu_ScheduledReadTriggerStartup(tr::now);
	case ScheduledRead::TriggerType::Interval:
		return tr::ayu_ScheduledReadIntervalSummary(
			tr::now,
			lt_item,
			QString::number(rule.intervalMinutes));
	case ScheduledRead::TriggerType::Weekly:
		return FormatDaysSummary(rule.daysMask)
			+ u" · "_q
			+ ScheduledRead::FormatTimesText(rule.times);
	}
	return QString();
}

QString FormatScopeLabel(
		not_null<Main::Session*> session,
		const ScheduledRead::Rule &rule) {
	QString base;
	if (rule.scope == ScheduledRead::ScopeType::All) {
		base = tr::ayu_ScheduledReadScopeAll(tr::now);
	} else if (rule.folderIds.size() == 1) {
		const auto fid = rule.folderIds.front();
		for (const auto &f : session->data().chatsFilters().list()) {
			if (f.id() == FilterId(fid)) {
				base = f.title().text.text;
				break;
			}
		}
		if (base.isEmpty()) {
			base = tr::ayu_ScheduledReadScopeFoldersCount(tr::now, lt_item, u"1"_q);
		}
	} else {
		base = tr::ayu_ScheduledReadScopeFoldersCount(
			tr::now,
			lt_item,
			QString::number(rule.folderIds.size()));
	}
	if (rule.includeArchived) {
		base += u" + "_q + tr::ayu_ScheduledReadArchivedShort(tr::now);
	}
	return base;
}

void ShowRuleEditor(
		not_null<Window::SessionController*> controller,
		std::optional<ScheduledRead::Rule> existing) {
	const auto session = &controller->session();
	const auto uid = session->userId().bare;
	const auto isNew = !existing.has_value();

	struct EditorState {
		ScheduledRead::Rule rule;
		Ui::InputField *intervalField = nullptr;
		Ui::InputField *timesField = nullptr;
		std::array<Ui::Checkbox*, 7> dayChecks{};
		std::vector<std::pair<int32, Ui::Checkbox*>> folderChecks;
	};
	const auto state = std::make_shared<EditorState>();
	if (existing) {
		state->rule = *existing;
	} else {
		state->rule.id = ScheduledRead::GenerateRuleId();
	}

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(isNew
			? tr::ayu_ScheduledReadAddRule()
			: tr::ayu_ScheduledReadEditRule());
		box->setWidth(st::boxWideWidth);

		const auto container = box->verticalLayout();
		const auto rebuildDynamic = std::make_shared<Fn<void()>>();

		const auto enabledBtn = container->add(object_ptr<Ui::SettingsButton>(
			container,
			tr::ayu_ScheduledReadRuleEnabled(),
			st::settingsButtonNoIcon));
		enabledBtn->toggleOn(rpl::single(state->rule.enabled));
		enabledBtn->toggledValue() | rpl::on_next([=](bool v) {
			state->rule.enabled = v;
		}, enabledBtn->lifetime());

		const auto triggerLabel = std::make_shared<rpl::event_stream<QString>>();
		const auto triggerNameFor = [](ScheduledRead::TriggerType t) {
			switch (t) {
			case ScheduledRead::TriggerType::Interval:
				return tr::ayu_ScheduledReadTriggerInterval(tr::now);
			case ScheduledRead::TriggerType::Weekly:
				return tr::ayu_ScheduledReadTriggerWeekly(tr::now);
			case ScheduledRead::TriggerType::OnStartup:
				return tr::ayu_ScheduledReadTriggerStartup(tr::now);
			}
			return QString();
		};
		const auto triggerBtn = AddButtonWithLabel(
			container,
			tr::ayu_ScheduledReadTriggerMode(),
			triggerLabel->events_starting_with(
				triggerNameFor(state->rule.trigger)),
			st::settingsButtonNoIcon);
		triggerBtn->setClickedCallback([=] {
			const std::vector<QString> options = {
				tr::ayu_ScheduledReadTriggerInterval(tr::now),
				tr::ayu_ScheduledReadTriggerWeekly(tr::now),
				tr::ayu_ScheduledReadTriggerStartup(tr::now),
			};
			const auto cur = int(state->rule.trigger);
			controller->show(Box([=](not_null<Ui::GenericBox*> pickBox) {
				SingleChoiceBox(pickBox, {
					.title = tr::ayu_ScheduledReadTriggerMode(),
					.options = options,
					.initialSelection = cur,
					.callback = [=](int idx) {
						state->rule.trigger = static_cast<ScheduledRead::TriggerType>(idx);
						triggerLabel->fire(triggerNameFor(state->rule.trigger));
						if (*rebuildDynamic) {
							(*rebuildDynamic)();
						}
					},
				});
			}));
		});

		const auto triggerArea = container->add(
			object_ptr<Ui::VerticalLayout>(container));

		Ui::AddSkip(container);
		Ui::AddDivider(container);
		Ui::AddSkip(container);

		const auto scopeLabel = std::make_shared<rpl::event_stream<QString>>();
		const auto scopeNameFor = [](ScheduledRead::ScopeType s) {
			return (s == ScheduledRead::ScopeType::Folders)
				? tr::ayu_ScheduledReadScopeFolders(tr::now)
				: tr::ayu_ScheduledReadScopeAll(tr::now);
		};
		const auto scopeBtn = AddButtonWithLabel(
			container,
			tr::ayu_ScheduledReadScopeMode(),
			scopeLabel->events_starting_with(
				scopeNameFor(state->rule.scope)),
			st::settingsButtonNoIcon);
		scopeBtn->setClickedCallback([=] {
			const std::vector<QString> options = {
				tr::ayu_ScheduledReadScopeAll(tr::now),
				tr::ayu_ScheduledReadScopeFolders(tr::now),
			};
			const auto cur = int(state->rule.scope);
			controller->show(Box([=](not_null<Ui::GenericBox*> pickBox) {
				SingleChoiceBox(pickBox, {
					.title = tr::ayu_ScheduledReadScopeMode(),
					.options = options,
					.initialSelection = cur,
					.callback = [=](int idx) {
						state->rule.scope = static_cast<ScheduledRead::ScopeType>(idx);
						scopeLabel->fire(scopeNameFor(state->rule.scope));
						if (*rebuildDynamic) {
							(*rebuildDynamic)();
						}
					},
				});
			}));
		});

		const auto folderArea = container->add(
			object_ptr<Ui::VerticalLayout>(container));

		const auto archivedBtn = container->add(object_ptr<Ui::SettingsButton>(
			container,
			tr::ayu_ScheduledReadIncludeArchived(),
			st::settingsButtonNoIcon));
		archivedBtn->toggleOn(rpl::single(state->rule.includeArchived));
		archivedBtn->toggledValue() | rpl::on_next([=](bool v) {
			state->rule.includeArchived = v;
		}, archivedBtn->lifetime());

		const auto syncInputsToState = [=] {
			if (state->intervalField) {
				bool ok = false;
				const auto mins = state->intervalField->getLastText().trimmed().toInt(&ok);
				if (ok && mins >= 1) {
					state->rule.intervalMinutes = mins;
				}
			}
			if (state->timesField) {
				state->rule.times = ScheduledRead::ParseTimesText(
					state->timesField->getLastText());
			}
			if (state->rule.trigger == ScheduledRead::TriggerType::Weekly) {
				uint8 mask = 0;
				for (int i = 0; i < 7; ++i) {
					if (state->dayChecks[i] && state->dayChecks[i]->checked()) {
						mask |= static_cast<uint8>(1u << i);
					}
				}
				state->rule.daysMask = mask;
			}
			if (state->rule.scope == ScheduledRead::ScopeType::Folders) {
				QVector<int32> fids;
				for (const auto &[fid, cb] : state->folderChecks) {
					if (cb && cb->checked()) {
						fids.push_back(fid);
					}
				}
				state->rule.folderIds = std::move(fids);
			}
		};

		*rebuildDynamic = [=] {
			syncInputsToState();
			triggerArea->clear();
			folderArea->clear();
			state->intervalField = nullptr;
			state->timesField = nullptr;
			state->dayChecks = {};
			state->folderChecks.clear();

			const auto checkPadding = style::margins(
				st::boxRowPadding.left(),
				st::defaultVerticalListSkip / 2,
				st::boxRowPadding.right(),
				st::defaultVerticalListSkip / 2);
			const auto fieldPadding = style::margins(
				st::boxRowPadding.left(),
				st::defaultVerticalListSkip / 2,
				st::boxRowPadding.right(),
				st::defaultVerticalListSkip);

			if (state->rule.trigger == ScheduledRead::TriggerType::Interval) {
				state->intervalField = triggerArea->add(
					object_ptr<Ui::InputField>(
						triggerArea,
						st::defaultInputField,
						tr::ayu_ScheduledReadIntervalPlaceholder(),
						QString::number(state->rule.intervalMinutes)),
					fieldPadding);
			} else if (state->rule.trigger == ScheduledRead::TriggerType::Weekly) {
				Ui::AddSkip(triggerArea, st::defaultVerticalListSkip / 2);
				for (int i = 0; i < 7; ++i) {
					const auto checked = (state->rule.daysMask & (1u << i)) != 0;
					state->dayChecks[i] = triggerArea->add(
						object_ptr<Ui::Checkbox>(
							triggerArea,
							DayShortName(i),
							checked,
							st::defaultBoxCheckbox),
						checkPadding);
				}
				state->timesField = triggerArea->add(
					object_ptr<Ui::InputField>(
						triggerArea,
						st::defaultInputField,
						tr::ayu_ScheduledReadTimesPlaceholder(),
						ScheduledRead::FormatTimesText(state->rule.times)),
					fieldPadding);
			}

			if (state->rule.scope == ScheduledRead::ScopeType::Folders) {
				Ui::AddSkip(folderArea, st::defaultVerticalListSkip / 2);
				const auto &filters = session->data().chatsFilters().list();
				for (const auto &f : filters) {
					const auto fid = int32(f.id());
					if (fid <= 0) {
						continue;
					}
					const auto checked = state->rule.folderIds.contains(fid);
					const auto cb = folderArea->add(
						object_ptr<Ui::Checkbox>(
							folderArea,
							f.title().text.text,
							checked,
							st::defaultBoxCheckbox),
						checkPadding);
					state->folderChecks.emplace_back(fid, cb);
				}
				if (state->folderChecks.empty()) {
					folderArea->add(
						object_ptr<Ui::FlatLabel>(
							folderArea,
							tr::ayu_ScheduledReadNoFolders(),
							st::boxDividerLabel),
						checkPadding);
				}
				Ui::AddSkip(folderArea, st::defaultVerticalListSkip / 2);
			}

			triggerArea->resizeToWidth(st::boxWideWidth);
			folderArea->resizeToWidth(st::boxWideWidth);
			container->resizeToWidth(st::boxWideWidth);
		};

		(*rebuildDynamic)();

		box->addButton(tr::lng_settings_save(), [=] {
			syncInputsToState();
			if (state->rule.trigger == ScheduledRead::TriggerType::Weekly) {
				if (state->rule.daysMask == 0 || state->rule.times.isEmpty()) {
					Ui::Toast::Show(tr::ayu_ScheduledReadInvalidWeekly(tr::now));
					return;
				}
			}
			if (state->rule.scope == ScheduledRead::ScopeType::Folders
				&& state->rule.folderIds.isEmpty()
				&& !state->rule.includeArchived) {
				Ui::Toast::Show(tr::ayu_ScheduledReadSelectFolder(tr::now));
				return;
			}
			auto rules = ScheduledRead::GetRules(uid);
			bool replaced = false;
			for (auto &r : rules) {
				if (r.id == state->rule.id) {
					r = state->rule;
					replaced = true;
					break;
				}
			}
			if (!replaced) {
				rules.push_back(state->rule);
			}
			ScheduledRead::SetRules(uid, std::move(rules));
			box->closeBox();
		});
		box->addButton(tr::lng_cancel(), [=] {
			box->closeBox();
		});
		if (!isNew) {
			box->addLeftButton(tr::lng_box_delete(), [=] {
				auto rules = ScheduledRead::GetRules(uid);
				rules.erase(
					std::remove_if(
						rules.begin(),
						rules.end(),
						[&](const ScheduledRead::Rule &r) {
							return r.id == state->rule.id;
						}),
					rules.end());
				ScheduledRead::SetRules(uid, std::move(rules));
				box->closeBox();
			}, st::attentionBoxButton);
		}
	}));
}

void BuildContent(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto session = &controller->session();
	const auto uid = session->userId().bare;

	builder.addSkip();
	builder.addSubsectionTitle(tr::ayu_ScheduledReadRulesTitle());

	builder.add([=](const BuildContext &ctx) {
		v::match(ctx, [&](const WidgetContext &wctx) {
			const auto listWrap = wctx.container->add(
				object_ptr<Ui::VerticalLayout>(wctx.container));
			const auto rebuild = [=] {
				listWrap->clear();
				const auto rules = ScheduledRead::GetRules(uid);
				if (rules.empty()) {
					listWrap->add(
						object_ptr<Ui::FlatLabel>(
							listWrap,
							tr::ayu_ScheduledReadEmpty(),
							st::boxDividerLabel),
						st::defaultSubsectionTitlePadding);
				} else {
					for (const auto &rule : rules) {
						const auto prefix = rule.enabled ? QString() : u"[OFF] "_q;
						const auto btn = AddButtonWithLabel(
							listWrap,
							rpl::single(prefix + FormatTriggerTitle(rule)),
							rpl::single(FormatScopeLabel(session, rule)),
							st::settingsButtonNoIcon);
						btn->setClickedCallback([=] {
							ShowRuleEditor(controller, rule);
						});
					}
				}
				listWrap->resizeToWidth(wctx.container->width());
			};
			rebuild();
			ScheduledRead::ConfigUpdates() | rpl::on_next([=] {
				rebuild();
			}, listWrap->lifetime());
		}, [&](const SearchContext &) {
		});
	});

	builder.addSkip();
	builder.addButton({
		.id = u"ayu/scheduled_read_add"_q,
		.title = tr::ayu_ScheduledReadAddRule(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			ShowRuleEditor(controller, std::nullopt);
		},
	});
	builder.addButton({
		.id = u"ayu/scheduled_read_run_now"_q,
		.title = tr::ayu_ScheduledReadRunAllNow(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			const auto rules = ScheduledRead::GetRules(uid);
			int ran = 0;
			for (const auto &r : rules) {
				if (r.enabled && ScheduledRead::RunRule(session, r, true)) {
					++ran;
				}
			}
			if (ran > 0) {
				Ui::Toast::Show(tr::ayu_ScheduledReadDoneToast(tr::now));
			}
		},
	});
	builder.addButton({
		.id = u"ayu/scheduled_read_sread"_q,
		.title = tr::ayu_SReadMessages(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			const auto callback = [=](Fn<void()> &&close) {
				auto &ghost = AyuSettings::ghost(&controller->session());
				const auto prev = ghost.sendReadMessages();
				ghost.setSendReadMessages(true);

				auto chats = controller->session().data().chatsList();
				MarkAsReadChatList(chats);

				dispatchToMainThread(crl::guard(controller, [=] {
					AyuSettings::ghost(
						&controller->session()
					).setSendReadMessages(prev);
				}), 200);
				close();
			};
			controller->show(Ui::MakeConfirmBox({
				.text = tr::ayu_ReadConfirmationBoxQuestion(),
				.confirmed = callback,
				.confirmText = tr::ayu_ReadConfirmationBoxActionText(),
			}));
		},
	});
	builder.addSkip();
}

const auto kMeta = BuildHelper({
	.id = AyuScheduledRead::Id(),
	.parentId = AyuMod::Id(),
	.title = &tr::ayu_CategoryScheduledRead,
	.icon = &st::menuIconSchedule,
}, [](SectionBuilder &builder) {
	BuildContent(builder);
});

} // namespace

rpl::producer<QString> AyuScheduledRead::title() {
	return tr::ayu_CategoryScheduledRead();
}

AyuScheduledRead::AyuScheduledRead(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void AyuScheduledRead::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type AyuScheduledReadId() {
	return AyuScheduledRead::Id();
}

} // namespace Settings
