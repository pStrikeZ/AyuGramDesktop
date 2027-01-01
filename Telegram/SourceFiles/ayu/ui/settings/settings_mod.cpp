#include "ayu/ui/settings/settings_mod.h"

#include "ayu/ayu_mod_settings.h"
#include "ayu/ui/settings/settings_comment_relay.h"
#include "ayu/ui/settings/settings_main.h"
#include "ayu/ui/settings/settings_scheduled_read.h"
#include "base/algorithm.h"
#include "base/event_filter.h"
#include "base/unique_qptr.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "lang/lang_keys.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "styles/style_boxes.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/wrap/vertical_layout_reorder.h"
#include "window/window_session_controller.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtGui/QCursor>
#include <QtWidgets/QFileDialog>

namespace Settings {

using namespace Builder;

namespace {

constexpr int kFontWeightOptions[] = {
	0, 100, 200, 300, 350, 400, 450, 500, 550, 600, 650, 700, 800, 900
};

[[nodiscard]] QString FormatFontWeightOption(int weight) {
	switch (weight) {
	case 0: return tr::ayu_ModCustomFontWeightAuto(tr::now);
	case 100: return u"100 (Thin)"_q;
	case 200: return u"200 (ExtraLight)"_q;
	case 300: return u"300 (Light)"_q;
	case 400: return u"400 (Regular)"_q;
	case 500: return u"500 (Medium)"_q;
	case 600: return u"600 (SemiBold)"_q;
	case 700: return u"700 (Bold)"_q;
	case 800: return u"800 (ExtraBold)"_q;
	case 900: return u"900 (Black)"_q;
	default: return QString::number(weight);
	}
}

[[nodiscard]] QString FormatFontWeightShort(int weight) {
	return (weight > 0)
		? QString::number(weight)
		: tr::ayu_ModCustomFontWeightAuto(tr::now);
}

void ShowFontWeightPicker(
		not_null<Window::SessionController*> controller,
		rpl::producer<QString> title,
		int current,
		Fn<void(int)> onSelected) {
	auto options = std::vector<QString>();
	auto initial = 0;
	for (auto i = 0; i != int(std::size(kFontWeightOptions)); ++i) {
		options.push_back(FormatFontWeightOption(kFontWeightOptions[i]));
		if (kFontWeightOptions[i] == current) {
			initial = i;
		}
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		SingleChoiceBox(box, SingleChoiceBoxArgs{
			.title = title,
			.options = options,
			.initialSelection = initial,
			.callback = [=](int index) {
				if (index >= 0 && index < int(std::size(kFontWeightOptions))) {
					onSelected(kFontWeightOptions[index]);
				}
			},
		});
	}));
}

[[nodiscard]] QString DefaultSystemFontsDir() {
#ifdef Q_OS_WIN
	const auto winDir = QString::fromLocal8Bit(qgetenv("WINDIR"));
	return (winDir.isEmpty() ? u"C:/Windows"_q : winDir) + u"/Fonts"_q;
#elif defined Q_OS_MAC
	return u"/Library/Fonts"_q;
#else
	if (QDir(u"/run/host/fonts"_q).exists()) {
		return u"/run/host/fonts"_q;
	}
	return u"/usr/share/fonts"_q;
#endif
}

void ShowAddFontPathBox(
		not_null<Ui::GenericBox*> box,
		Fn<void(std::vector<QString>)> onAdded) {
	box->setTitle(tr::ayu_ModCustomFontFilesAddPath());
	box->setWidth(st::boxWideWidth);

	const auto field = box->addRow(
		object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::MultiLine,
			tr::ayu_ModCustomFontFilesPathPlaceholder()));

	box->setFocusCallback([=] {
		field->setFocusFast();
	});
	box->addButton(tr::lng_settings_save(), [=] {
		const auto lines = field->getLastText().split(u'\n', Qt::SkipEmptyParts);
		auto paths = std::vector<QString>();
		for (auto line : lines) {
			line = line.trimmed();
			if (line.size() >= 2
				&& ((line.front() == u'"' && line.back() == u'"')
					|| (line.front() == u'\'' && line.back() == u'\''))) {
				line = line.mid(1, line.size() - 2).trimmed();
			}
			if (!line.isEmpty()) {
				paths.push_back(QDir::cleanPath(line));
			}
		}
		box->closeBox();
		if (!paths.empty() && onAdded) {
			onAdded(std::move(paths));
		}
	});
	box->addButton(tr::lng_cancel(), [=] {
		box->closeBox();
	});
}

void BuildCustomFontsContent(SectionBuilder &builder) {
	const auto controller = builder.controller();

	builder.addSkip();
	builder.add([=](const BuildContext &ctx) {
		v::match(ctx, [=](const WidgetContext &wctx) {
		const auto container = wctx.container;
		const auto dirty = container->lifetime().make_state<bool>(false);
		const auto menu = container->lifetime().make_state<base::unique_qptr<Ui::PopupMenu>>();
		const auto reorder = container->lifetime().make_state<std::unique_ptr<Ui::VerticalLayoutReorder>>();
		const auto reorderLifetime = container->lifetime().make_state<rpl::lifetime>();

		container->add(
			object_ptr<Ui::FlatLabel>(
				container,
				tr::ayu_ModCustomFontFilesAbout(),
				st::boxDividerLabel),
			st::defaultSubsectionTitlePadding);
		Ui::AddSkip(container);

		const auto listWrap = container->add(
			object_ptr<Ui::VerticalLayout>(container));

		Ui::AddSkip(container);
		Ui::AddDivider(container);
		Ui::AddSkip(container);

		const auto actionsWrap = container->add(
			object_ptr<Ui::VerticalLayout>(container));

		const auto rebuild = std::make_shared<Fn<void()>>();
		const auto appendPaths = [=](const std::vector<QString> &paths) {
			auto updated = AyuModSettings::CustomFontFiles();
			auto added = false;
			for (const auto &path : paths) {
				if (ranges::find(updated, path) == end(updated)) {
					updated.push_back(path);
					added = true;
				}
			}
			if (added) {
				*dirty = true;
				AyuModSettings::SetCustomFontFiles(std::move(updated));
				(*rebuild)();
			}
		};

		const auto addOpenSansBtn = actionsWrap->add(
			object_ptr<Ui::SettingsButton>(
				actionsWrap,
				tr::ayu_ModCustomFontFilesAddOpenSans(),
				st::settingsButtonNoIcon));
		addOpenSansBtn->setClickedCallback([=] {
			appendPaths({ u"builtin:Open Sans"_q });
		});
		const auto addSystemBtn = actionsWrap->add(
			object_ptr<Ui::SettingsButton>(
				actionsWrap,
				tr::ayu_ModCustomFontFilesAddSystem(),
				st::settingsButtonNoIcon));
		addSystemBtn->setClickedCallback([=] {
			const auto filter = u"Font Files (*.ttf *.otf *.ttc *.otc);;All Files (*)"_q;
			const auto paths = QFileDialog::getOpenFileNames(
				container.get(),
				tr::ayu_ModCustomFontFilesAddSystem(tr::now),
				DefaultSystemFontsDir(),
				filter,
				nullptr,
				QFileDialog::DontUseNativeDialog);
			if (!paths.isEmpty()) {
				auto list = std::vector<QString>();
				list.reserve(paths.size());
				for (const auto &p : paths) {
					list.push_back(QDir::cleanPath(p));
				}
				appendPaths(list);
			}
		});
		const auto addPathBtn = actionsWrap->add(
			object_ptr<Ui::SettingsButton>(
				actionsWrap,
				tr::ayu_ModCustomFontFilesAddPath(),
				st::settingsButtonNoIcon));
		addPathBtn->setClickedCallback([=] {
			controller->show(Box(
				ShowAddFontPathBox,
				crl::guard(container, appendPaths)));
		});
		const auto addBtn = actionsWrap->add(
			object_ptr<Ui::SettingsButton>(
				actionsWrap,
				tr::ayu_ModCustomFontFilesAdd(),
				st::settingsButtonNoIcon));
		addBtn->setClickedCallback([=] {
			const auto filter = u"Font Files (*.ttf *.otf *.ttc *.otc);;All Files (*)"_q;
			FileDialog::GetOpenPaths(
				container.get(),
				tr::ayu_ModCustomFontFilesAdd(tr::now),
				filter,
				crl::guard(container, [=](FileDialog::OpenResult &&result) {
					if (result.paths.isEmpty()) {
						return;
					}
					auto list = std::vector<QString>();
					list.reserve(result.paths.size());
					for (const auto &p : result.paths) {
						list.push_back(QDir::cleanPath(p));
					}
					appendPaths(list);
				}));
		});

		const auto footerWrap = container->add(
			object_ptr<Ui::VerticalLayout>(container));

		*rebuild = [=] {
			*menu = nullptr;
			reorderLifetime->destroy();
			reorder->reset();
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			while (footerWrap->count() > 0) {
				delete footerWrap->widgetAt(0);
			}
			const auto files = AyuModSettings::CustomFontFiles();
			if (files.empty()) {
				listWrap->add(
					object_ptr<Ui::FlatLabel>(
						listWrap,
						tr::ayu_ModCustomFontFilesEmpty(),
						st::boxDividerLabel),
					st::defaultSubsectionTitlePadding);
			} else {
				for (auto i = 0; i != int(files.size()); ++i) {
					const auto path = files[i];
					const auto isBuiltIn = path.startsWith(u"builtin:"_q);
					const auto displayName = isBuiltIn
						? path.mid(8).trimmed()
						: QFileInfo(path).fileName();
					const auto title = QString::number(i + 1)
						+ u". "_q
						+ displayName;
					const auto family = AyuModSettings::InspectCustomFontFile(path);
					const auto [fileRegW, fileBldW] = AyuModSettings::CustomFontFileWeight(path);
					const auto role = isBuiltIn
						? AyuModSettings::CustomFontRole::Both
						: AyuModSettings::CustomFontFileRole(path);
					const auto synthBold = !isBuiltIn
						&& (role == AyuModSettings::CustomFontRole::Both)
						&& AyuModSettings::CustomFontFileSyntheticBold(path);
					auto label = isBuiltIn
						? tr::ayu_ModCustomFontFilesBuiltIn(tr::now)
						: (family.isEmpty()
							? tr::ayu_ModCustomFontFilesMissing(tr::now)
							: family);
					if (role == AyuModSettings::CustomFontRole::RegularOnly) {
						label += u" · "_q
							+ tr::ayu_ModCustomFontRoleRegular(tr::now);
					} else if (role == AyuModSettings::CustomFontRole::BoldOnly) {
						label += u" · "_q
							+ tr::ayu_ModCustomFontRoleBold(tr::now);
					} else if (synthBold) {
						label += u" · "_q
							+ tr::ayu_ModCustomFontSyntheticBoldShort(tr::now);
					}
					if (!isBuiltIn && (fileRegW > 0 || fileBldW > 0)) {
						label += u" · "_q
							+ FormatFontWeightShort(fileRegW)
							+ u"/"_q
							+ FormatFontWeightShort(fileBldW);
					}
					const auto btn = AddButtonWithLabel(
						listWrap,
						rpl::single(title),
						rpl::single(label),
						st::settingsButton,
						{ &st::stickersReorderIcon });
					base::install_event_filter(btn, [=](not_null<QEvent*> e) {
						if (e->type() != QEvent::ContextMenu) {
							return base::EventFilterResult::Continue;
						}
						*menu = base::make_unique_q<Ui::PopupMenu>(
							btn,
							st::defaultPopupMenu);
						if (!isBuiltIn) {
							const auto curRole = AyuModSettings::CustomFontFileRole(path);
							const auto addRoleAction = [&](
									AyuModSettings::CustomFontRole targetRole,
									const QString &text) {
								const auto prefix = (curRole == targetRole)
									? u"✓ "_q
									: QString();
								(*menu)->addAction(prefix + text, [=] {
									if (AyuModSettings::CustomFontFileRole(path) != targetRole) {
										*dirty = true;
										AyuModSettings::SetCustomFontFileRole(path, targetRole);
										Ui::PostponeCall(container, [=] {
											(*rebuild)();
										});
									}
								});
							};
							addRoleAction(
								AyuModSettings::CustomFontRole::Both,
								tr::ayu_ModCustomFontRoleBoth(tr::now));
							addRoleAction(
								AyuModSettings::CustomFontRole::RegularOnly,
								tr::ayu_ModCustomFontRoleRegular(tr::now));
							addRoleAction(
								AyuModSettings::CustomFontRole::BoldOnly,
								tr::ayu_ModCustomFontRoleBold(tr::now));
							if (curRole == AyuModSettings::CustomFontRole::Both) {
								const auto curSynth =
									AyuModSettings::CustomFontFileSyntheticBold(path);
								(*menu)->addAction(
									(curSynth ? u"✓ "_q : QString())
										+ tr::ayu_ModCustomFontSyntheticBold(tr::now),
									[=] {
										*dirty = true;
										AyuModSettings::SetCustomFontFileSyntheticBold(
											path,
											!curSynth);
										Ui::PostponeCall(container, [=] {
											(*rebuild)();
										});
									});
							}
							(*menu)->addSeparator();
							(*menu)->addAction(
								tr::ayu_ModCustomFontWeightRegular(tr::now),
								[=] {
									const auto [curReg, curBld] =
										AyuModSettings::CustomFontFileWeight(path);
									ShowFontWeightPicker(
										controller,
										tr::ayu_ModCustomFontWeightRegular(),
										curReg,
										crl::guard(container, [=](int w) {
											if (w != curReg) {
												*dirty = true;
												AyuModSettings::SetCustomFontFileWeight(
													path,
													w,
													curBld);
												Ui::PostponeCall(container, [=] {
													(*rebuild)();
												});
											}
										}));
								});
							(*menu)->addAction(
								tr::ayu_ModCustomFontWeightBold(tr::now),
								[=] {
									const auto [curReg, curBld] =
										AyuModSettings::CustomFontFileWeight(path);
									ShowFontWeightPicker(
										controller,
										tr::ayu_ModCustomFontWeightBold(),
										curBld,
										crl::guard(container, [=](int w) {
											if (w != curBld) {
												*dirty = true;
												AyuModSettings::SetCustomFontFileWeight(
													path,
													curReg,
													w);
												Ui::PostponeCall(container, [=] {
													(*rebuild)();
												});
											}
										}));
								});
							(*menu)->addSeparator();
						}
						(*menu)->addAction(
							tr::ayu_ModCustomFontFilesRemove(tr::now),
							[=] {
								auto updated = AyuModSettings::CustomFontFiles();
								if (const auto it = ranges::find(updated, path);
										it != end(updated)) {
									updated.erase(it);
									*dirty = true;
									AyuModSettings::SetCustomFontFiles(std::move(updated));
									Ui::PostponeCall(container, [=] {
										(*rebuild)();
									});
								}
							});
						(*menu)->popup(QCursor::pos());
						return base::EventFilterResult::Cancel;
					});
				}
				if (files.size() > 1) {
					*reorder = std::make_unique<Ui::VerticalLayoutReorder>(listWrap);
					(*reorder)->start();
					(*reorder)->updates(
					) | rpl::on_next([=](Ui::VerticalLayoutReorder::Single data) {
						if (data.state == Ui::VerticalLayoutReorder::State::Applied) {
							auto updated = AyuModSettings::CustomFontFiles();
							if (data.oldPosition >= 0
								&& data.newPosition >= 0
								&& data.oldPosition < int(updated.size())
								&& data.newPosition < int(updated.size())) {
								base::reorder(
									updated,
									data.oldPosition,
									data.newPosition);
								*dirty = true;
								AyuModSettings::SetCustomFontFiles(std::move(updated));
								Ui::PostponeCall(container, [=] {
									(*rebuild)();
								});
							}
						}
					}, *reorderLifetime);
				}
			}
			if (!files.empty() || *dirty) {
				Ui::AddSkip(footerWrap);
				Ui::AddDivider(footerWrap);
				Ui::AddSkip(footerWrap);
				if (*dirty) {
					const auto restartBtn = footerWrap->add(
						object_ptr<Ui::SettingsButton>(
							footerWrap,
							tr::ayu_ModCustomFontFilesRestart(),
							st::settingsButtonNoIcon));
					restartBtn->setClickedCallback([] {
						Core::Restart();
					});
				}
				if (!files.empty()) {
					const auto clearBtn = footerWrap->add(
						object_ptr<Ui::SettingsButton>(
							footerWrap,
							tr::ayu_ModCustomFontFilesClear(),
							st::settingsAttentionButton));
					clearBtn->setClickedCallback([=] {
						*dirty = true;
						AyuModSettings::SetCustomFontFiles({});
						(*rebuild)();
					});
				}
			}
			if (container->width() > 0) {
				listWrap->resizeToWidth(container->width());
				footerWrap->resizeToWidth(container->width());
			}
		};

		(*rebuild)();
		}, [&](const SearchContext &) {
		});
	});
	builder.addSkip();
}

void BuildFixEmbedPlusContent(SectionBuilder &builder) {
	builder.addSkip();
	const auto controller = builder.controller();
	const auto showTextInputBox = [=](
			rpl::producer<QString> title,
			rpl::producer<QString> placeholder,
			const QString &initial,
			Fn<void(QString)> onSave) {
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			box->setTitle(title);
			const auto field = box->addRow(
				object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					placeholder,
					initial));
			box->setFocusCallback([=] {
				field->setFocusFast();
			});
			const auto save = [=] {
				onSave(field->getLastText());
				box->closeBox();
			};
			field->submits() | rpl::on_next(save, field->lifetime());
			box->addButton(tr::lng_settings_save(), save);
			box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		}));
	};

	const auto addToggle = [&](
			const QString &id,
			rpl::producer<QString> title,
			bool initial,
			Fn<void(bool)> setter) {
		const auto btn = builder.addButton({
			.id = id,
			.title = std::move(title),
			.st = &st::settingsButtonNoIcon,
			.toggled = rpl::single(initial),
		});
		if (btn) {
			btn->toggledValue() | rpl::on_next([=](bool v) {
				setter(v);
			}, btn->lifetime());
		}
	};

	addToggle(
		u"ayu/mod_twitter_fixupx_iv"_q,
		tr::ayu_ModTwitterFixupxIv(),
		AyuModSettings::TwitterFixupxIv(),
		[](bool v) { AyuModSettings::SetTwitterFixupxIv(v); });
	builder.addButton({
		.id = u"ayu/mod_fxembed_twitter_domain"_q,
		.title = tr::ayu_ModFxEmbedTwitterDomain(),
		.st = &st::settingsButtonNoIcon,
		.label = rpl::single(
			rpl::empty
		) | rpl::then(
			AyuModSettings::FxEmbedSettingsChanges()
		) | rpl::map([] {
			return AyuModSettings::FxEmbedTwitterDomain();
		}),
		.onClick = [=] {
			showTextInputBox(
				tr::ayu_ModFxEmbedTwitterDomain(),
				tr::ayu_ModFxEmbedDomainPlaceholder(),
				AyuModSettings::FxEmbedTwitterDomain(),
				[](QString val) {
					AyuModSettings::SetFxEmbedTwitterDomain(val);
				});
		},
	});
	addToggle(
		u"ayu/mod_fxembed_bluesky_iv"_q,
		tr::ayu_ModFxEmbedBlueskyIv(),
		AyuModSettings::FxEmbedBlueskyIv(),
		[](bool v) { AyuModSettings::SetFxEmbedBlueskyIv(v); });
	builder.addButton({
		.id = u"ayu/mod_fxembed_bluesky_domain"_q,
		.title = tr::ayu_ModFxEmbedBlueskyDomain(),
		.st = &st::settingsButtonNoIcon,
		.label = rpl::single(
			rpl::empty
		) | rpl::then(
			AyuModSettings::FxEmbedSettingsChanges()
		) | rpl::map([] {
			return AyuModSettings::FxEmbedBlueskyDomain();
		}),
		.onClick = [=] {
			showTextInputBox(
				tr::ayu_ModFxEmbedBlueskyDomain(),
				tr::ayu_ModFxEmbedDomainPlaceholder(),
				AyuModSettings::FxEmbedBlueskyDomain(),
				[](QString val) {
					AyuModSettings::SetFxEmbedBlueskyDomain(val);
				});
		},
	});
	builder.addButton({
		.id = u"ayu/mod_fxembed_translate_lang"_q,
		.title = tr::ayu_ModFxEmbedTranslateLang(),
		.st = &st::settingsButtonNoIcon,
		.label = rpl::single(
			rpl::empty
		) | rpl::then(
			AyuModSettings::FxEmbedSettingsChanges()
		) | rpl::map([] {
			const auto lang = AyuModSettings::FxEmbedTranslateLang();
			return lang.isEmpty()
				? tr::ayu_ModFxEmbedTranslateOff(tr::now)
				: lang;
		}),
		.onClick = [=] {
			showTextInputBox(
				tr::ayu_ModFxEmbedTranslateLang(),
				tr::ayu_ModFxEmbedTranslatePlaceholder(),
				AyuModSettings::FxEmbedTranslateLang(),
				[](QString val) {
					AyuModSettings::SetFxEmbedTranslateLang(val);
				});
		},
	});
	addToggle(
		u"ayu/mod_fxembed_resolve_tco"_q,
		tr::ayu_ModFxEmbedResolveTco(),
		AyuModSettings::FxEmbedResolveTco(),
		[](bool v) { AyuModSettings::SetFxEmbedResolveTco(v); });
	builder.addSkip();
}

[[nodiscard]] QString ComposeBarItemTitle(
		const QString &id,
		bool sendAsMerged) {
	if (id == u"__field__"_q) {
		return tr::ayu_ModComposeBarAnchorField(tr::now);
	} else if (id == u"__hidden__"_q) {
		return tr::ayu_ModComposeBarAnchorHidden(tr::now);
	} else if (id == u"attach"_q) {
		return tr::ayu_ModComposeBarItemAttach(tr::now);
	} else if (id == u"send_as"_q) {
		return tr::ayu_ModComposeBarItemSendAs(tr::now);
	} else if (id == u"emoji"_q) {
		return tr::ayu_ModComposeBarItemEmoji(tr::now);
	} else if (id == u"send"_q) {
		return sendAsMerged
			? tr::ayu_ModComposeBarItemSendAndSendAs(tr::now)
			: tr::ayu_ModComposeBarItemSend(tr::now);
	} else if (id == u"voice"_q) {
		return tr::ayu_ModComposeBarItemVoice(tr::now);
	} else if (id == u"commands"_q) {
		return tr::ayu_ModComposeBarItemCommands(tr::now);
	} else if (id == u"scheduled"_q) {
		return tr::ayu_ModComposeBarItemScheduled(tr::now);
	} else if (id == u"silent"_q) {
		return tr::ayu_ModComposeBarItemSilent(tr::now);
	} else if (id == u"ttl"_q) {
		return tr::ayu_ModComposeBarItemTtl(tr::now);
	} else if (id == u"gift"_q) {
		return tr::ayu_ModComposeBarItemGift(tr::now);
	}
	return id;
}

void BuildComposeBarContent(SectionBuilder &builder) {
	builder.addSkip();
	const auto enableBtn = builder.addButton({
		.id = u"ayu/mod_compose_bar_enable"_q,
		.title = tr::ayu_ModComposeBarEnable(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(AyuModSettings::ComposeBarCustomLayout()),
	});
	if (enableBtn) {
		enableBtn->toggledValue() | rpl::on_next([](bool v) {
			AyuModSettings::SetComposeBarCustomLayout(v);
		}, enableBtn->lifetime());
	}
	const auto hideEmptyBtn = builder.addButton({
		.id = u"ayu/mod_compose_bar_hide_send_empty"_q,
		.title = tr::ayu_ModComposeBarHideSendWhenEmpty(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(AyuModSettings::ComposeBarHideSendWhenEmpty()),
	});
	if (hideEmptyBtn) {
		hideEmptyBtn->toggledValue() | rpl::on_next([](bool v) {
			AyuModSettings::SetComposeBarHideSendWhenEmpty(v);
		}, hideEmptyBtn->lifetime());
	}
	const auto sendAsSlotBtn = builder.addButton({
		.id = u"ayu/mod_compose_bar_send_as_in_send"_q,
		.title = tr::ayu_ModComposeBarSendAsInSendSlot(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(AyuModSettings::ComposeBarSendAsInSendSlot()),
	});
	if (sendAsSlotBtn) {
		sendAsSlotBtn->toggledValue() | rpl::on_next([](bool v) {
			AyuModSettings::SetComposeBarSendAsInSendSlot(v);
		}, sendAsSlotBtn->lifetime());
	}
	builder.addSkip();
	builder.addDividerText(tr::ayu_ModComposeBarAbout());
	builder.addSkip();

	builder.add([=](const BuildContext &ctx) {
		v::match(ctx, [=](const WidgetContext &wctx) {
			const auto container = wctx.container;
			const auto listWrap = container->add(
				object_ptr<Ui::VerticalLayout>(container));
			const auto footerWrap = container->add(
				object_ptr<Ui::VerticalLayout>(container));

			const auto reorder = container->lifetime().make_state<
				std::unique_ptr<Ui::VerticalLayoutReorder>>();
			const auto reorderLifetime = container->lifetime().make_state<
				rpl::lifetime>();
			const auto zoneLabels = container->lifetime().make_state<
				std::map<QString, std::shared_ptr<rpl::variable<QString>>>>();
			const auto rebuild = std::make_shared<Fn<void()>>();

			const auto findScrollArea = [container]() -> Ui::ScrollArea* {
				for (auto p = container->parentWidget(); p; p = p->parentWidget()) {
					if (const auto scroll = dynamic_cast<Ui::ScrollArea*>(p)) {
						return scroll;
					}
				}
				return nullptr;
			};
			const auto refreshZoneLabels = [=](const std::vector<QString> &order) {
				auto zone = 0;
				for (const auto &id : order) {
					const auto isAnchor = (id == u"__field__"_q
						|| id == u"__hidden__"_q);
					if (id == u"__field__"_q) {
						zone = 1;
					} else if (id == u"__hidden__"_q) {
						zone = 2;
					}
					if (const auto it = zoneLabels->find(id);
						it != zoneLabels->end()) {
						*(it->second) = isAnchor
							? QString()
							: (zone == 0)
							? u"L"_q
							: (zone == 1)
							? u"R"_q
							: u"—"_q;
					}
				}
			};

			*rebuild = [=] {
				const auto scroll = findScrollArea();
				const auto savedScrollTop = scroll ? scroll->scrollTop() : 0;
				reorderLifetime->destroy();
				reorder->reset();
				zoneLabels->clear();
				while (listWrap->count() > 0) {
					delete listWrap->widgetAt(0);
				}
				while (footerWrap->count() > 0) {
					delete footerWrap->widgetAt(0);
				}

				const auto sendAsMerged =
					AyuModSettings::ComposeBarSendAsInSendSlot();
				const auto fullOrder = AyuModSettings::ComposeBarOrder();
				auto displayedOrder = std::vector<QString>();
				displayedOrder.reserve(fullOrder.size());
				for (const auto &id : fullOrder) {
					if (sendAsMerged && id == u"send_as"_q) {
						continue;
					}
					displayedOrder.push_back(id);
				}
				for (const auto &id : displayedOrder) {
					const auto isAnchor = (id == u"__field__"_q
						|| id == u"__hidden__"_q);
					auto labelVar = std::make_shared<rpl::variable<QString>>();
					(*zoneLabels)[id] = labelVar;
					AddButtonWithLabel(
						listWrap,
						rpl::single(ComposeBarItemTitle(id, sendAsMerged)),
						labelVar->value(),
						isAnchor
							? st::settingsButtonActive
							: st::settingsButton,
						isAnchor
							? IconDescriptor{}
							: IconDescriptor{ &st::stickersReorderIcon });
				}
				refreshZoneLabels(displayedOrder);

				const auto liveOrder =
					std::make_shared<std::vector<QString>>(displayedOrder);
				*reorder = std::make_unique<Ui::VerticalLayoutReorder>(listWrap);
				(*reorder)->start();
				(*reorder)->updates(
				) | rpl::on_next([=](Ui::VerticalLayoutReorder::Single data) {
					if (data.state == Ui::VerticalLayoutReorder::State::Applied) {
						if (data.oldPosition >= 0
							&& data.newPosition >= 0
							&& data.oldPosition < int(liveOrder->size())
							&& data.newPosition < int(liveOrder->size())) {
							base::reorder(
								*liveOrder,
								data.oldPosition,
								data.newPosition);
							auto toSave = *liveOrder;
							if (sendAsMerged) {
								const auto prev = AyuModSettings::ComposeBarOrder();
								const auto oldIdx = int(ranges::find(
									prev,
									u"send_as"_q) - prev.begin());
								const auto insertPos = std::clamp(
									oldIdx,
									0,
									int(toSave.size()));
								toSave.insert(
									toSave.begin() + insertPos,
									u"send_as"_q);
							}
							AyuModSettings::SetComposeBarOrder(toSave);
							const auto saved = AyuModSettings::ComposeBarOrder();
							auto savedDisplayed = std::vector<QString>();
							for (const auto &id : saved) {
								if (sendAsMerged && id == u"send_as"_q) {
									continue;
								}
								savedDisplayed.push_back(id);
							}
							if (savedDisplayed == *liveOrder) {
								refreshZoneLabels(savedDisplayed);
							} else {
								Ui::PostponeCall(container, [=] {
									(*rebuild)();
								});
							}
						}
					}
				}, *reorderLifetime);

				Ui::AddSkip(footerWrap);
				Ui::AddDivider(footerWrap);
				Ui::AddSkip(footerWrap);
				const auto resetBtn = footerWrap->add(
					object_ptr<Ui::SettingsButton>(
						footerWrap,
						tr::ayu_ModComposeBarReset(),
						st::settingsAttentionButton));
				resetBtn->setClickedCallback([=] {
					AyuModSettings::ResetComposeBarOrder();
					Ui::PostponeCall(container, [=] {
						(*rebuild)();
					});
				});

				if (container->width() > 0) {
					listWrap->resizeToWidth(container->width());
					footerWrap->resizeToWidth(container->width());
				}
				if (scroll && savedScrollTop > 0) {
					Ui::PostponeCall(scroll, [=] {
						scroll->scrollToY(savedScrollTop);
					});
				}
			};

			if (sendAsSlotBtn) {
				sendAsSlotBtn->toggledValue(
				) | rpl::skip(1) | rpl::on_next([=](bool) {
					Ui::PostponeCall(container, [=] {
						(*rebuild)();
					});
				}, container->lifetime());
			}
			(*rebuild)();
		}, [&](const SearchContext &) {
		});
	});
	builder.addSkip();
}

void BuildContent(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSectionButton({
		.title = tr::ayu_CategoryCommentRelay(),
		.targetSection = AyuCommentRelay::Id(),
		.icon = { &st::menuIconChatBubble },
	});
	builder.addSectionButton({
		.title = tr::ayu_CategoryScheduledRead(),
		.targetSection = AyuScheduledRead::Id(),
		.icon = { &st::menuIconSchedule },
	});
	builder.addSectionButton({
		.title = tr::ayu_ModCustomFontFiles(),
		.targetSection = AyuCustomFonts::Id(),
		.icon = { &st::menuIconFont },
	});
	builder.addSectionButton({
		.title = tr::ayu_ModFixEmbedPlus(),
		.targetSection = AyuFixEmbedPlus::Id(),
		.icon = { &st::menuIconLink },
	});
	builder.addSectionButton({
		.title = tr::ayu_ModComposeBarLayout(),
		.targetSection = AyuComposeBar::Id(),
		.icon = { &st::menuIconManage },
	});

	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	const auto collapseBtn = builder.addButton({
		.id = u"ayu/mod_collapse_top_bar_actions"_q,
		.title = tr::ayu_ModCollapseTopBarActions(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(AyuModSettings::CollapseTopBarActions()),
	});
	if (collapseBtn) {
		collapseBtn->toggledValue() | rpl::on_next([](bool v) {
			AyuModSettings::SetCollapseTopBarActions(v);
		}, collapseBtn->lifetime());
	}
	builder.addSkip();
}

const auto kMeta = BuildHelper({
	.id = AyuMod::Id(),
	.parentId = AyuMain::Id(),
	.title = &tr::ayu_CategoryMod,
	.icon = &st::menuIconExperimental,
}, [](SectionBuilder &builder) {
	BuildContent(builder);
});

const auto kCustomFontsMeta = BuildHelper({
	.id = AyuCustomFonts::Id(),
	.parentId = AyuMod::Id(),
	.title = &tr::ayu_ModCustomFontFiles,
	.icon = &st::menuIconFont,
}, [](SectionBuilder &builder) {
	BuildCustomFontsContent(builder);
});

const auto kFixEmbedPlusMeta = BuildHelper({
	.id = AyuFixEmbedPlus::Id(),
	.parentId = AyuMod::Id(),
	.title = &tr::ayu_ModFixEmbedPlus,
	.icon = &st::menuIconLink,
}, [](SectionBuilder &builder) {
	BuildFixEmbedPlusContent(builder);
});

const auto kComposeBarMeta = BuildHelper({
	.id = AyuComposeBar::Id(),
	.parentId = AyuMod::Id(),
	.title = &tr::ayu_ModComposeBarLayout,
	.icon = &st::menuIconManage,
}, [](SectionBuilder &builder) {
	BuildComposeBarContent(builder);
});

} // namespace

rpl::producer<QString> AyuMod::title() {
	return tr::ayu_CategoryMod();
}

AyuMod::AyuMod(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void AyuMod::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type AyuModId() {
	return AyuMod::Id();
}

rpl::producer<QString> AyuCustomFonts::title() {
	return tr::ayu_ModCustomFontFiles();
}

AyuCustomFonts::AyuCustomFonts(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void AyuCustomFonts::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kCustomFontsMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type AyuCustomFontsId() {
	return AyuCustomFonts::Id();
}

rpl::producer<QString> AyuFixEmbedPlus::title() {
	return tr::ayu_ModFixEmbedPlus();
}

AyuFixEmbedPlus::AyuFixEmbedPlus(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void AyuFixEmbedPlus::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kFixEmbedPlusMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type AyuFixEmbedPlusId() {
	return AyuFixEmbedPlus::Id();
}

rpl::producer<QString> AyuComposeBar::title() {
	return tr::ayu_ModComposeBarLayout();
}

AyuComposeBar::AyuComposeBar(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void AyuComposeBar::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kComposeBarMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type AyuComposeBarId() {
	return AyuComposeBar::Id();
}

} // namespace Settings
