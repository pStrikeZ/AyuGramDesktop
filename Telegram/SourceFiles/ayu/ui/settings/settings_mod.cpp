#include "ayu/ui/settings/settings_mod.h"

#include "ayu/ayu_mod_settings.h"
#include "ayu/ui/settings/settings_comment_relay.h"
#include "ayu/ui/settings/settings_main.h"
#include "ayu/ui/settings/settings_scheduled_read.h"
#include "base/unique_qptr.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "lang/lang_keys.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtGui/QCursor>
#include <QtWidgets/QFileDialog>

namespace Settings {

using namespace Builder;

namespace {

[[nodiscard]] QString FormatCustomFontFilesSummary(
		const std::vector<QString> &files) {
	if (files.empty()) {
		return tr::ayu_FontDefault(tr::now);
	}
	if (files.size() == 1) {
		const auto family = AyuModSettings::InspectCustomFontFile(files.front());
		return family.isEmpty()
			? QFileInfo(files.front()).fileName()
			: family;
	}
	return tr::ayu_ModCustomFontFilesCount(
		tr::now,
		lt_item,
		QString::number(files.size()));
}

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
			.title = std::move(title),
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

void ShowCustomFontFilesBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	box->setTitle(tr::ayu_ModCustomFontFiles());
	box->setWidth(st::boxWideWidth);

	const auto container = box->verticalLayout();
	const auto dirty = box->lifetime().make_state<bool>(false);
	const auto menu = box->lifetime().make_state<base::unique_qptr<Ui::PopupMenu>>();

	container->add(
		object_ptr<Ui::FlatLabel>(
			container,
			tr::ayu_ModCustomFontFilesAbout(),
			st::boxDividerLabel),
		st::defaultSubsectionTitlePadding);
	Ui::AddSkip(container);

	const auto listWrap = container->add(
		object_ptr<Ui::VerticalLayout>(container));

	const auto rebuild = std::make_shared<Fn<void()>>();
	*rebuild = [=] {
		while (listWrap->count() > 0) {
			delete listWrap->widgetAt(0);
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
				auto label = isBuiltIn
					? tr::ayu_ModCustomFontFilesBuiltIn(tr::now)
					: (family.isEmpty()
						? tr::ayu_ModCustomFontFilesMissing(tr::now)
						: family);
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
					st::settingsButtonNoIcon);
				btn->setClickedCallback([=] {
					*menu = base::make_unique_q<Ui::PopupMenu>(
						box,
						st::popupMenuWithIcons);
					if (i > 0) {
						(*menu)->addAction(
							tr::ayu_ModCustomFontFilesMoveUp(tr::now),
							[=] {
								auto updated = AyuModSettings::CustomFontFiles();
								if (i > 0 && i < int(updated.size())) {
									std::swap(updated[i], updated[i - 1]);
									*dirty = true;
									AyuModSettings::SetCustomFontFiles(std::move(updated));
									(*rebuild)();
								}
							});
					}
					if (i + 1 < int(files.size())) {
						(*menu)->addAction(
							tr::ayu_ModCustomFontFilesMoveDown(tr::now),
							[=] {
								auto updated = AyuModSettings::CustomFontFiles();
								if (i >= 0 && i + 1 < int(updated.size())) {
									std::swap(updated[i], updated[i + 1]);
									*dirty = true;
									AyuModSettings::SetCustomFontFiles(std::move(updated));
									(*rebuild)();
								}
							});
					}
					if (!isBuiltIn) {
						(*menu)->addAction(
							tr::ayu_ModCustomFontWeightRegular(tr::now),
							[=] {
								const auto [curReg, curBld] =
									AyuModSettings::CustomFontFileWeight(path);
								ShowFontWeightPicker(
									controller,
									tr::ayu_ModCustomFontWeightRegular(),
									curReg,
									crl::guard(box, [=](int w) {
										if (w != curReg) {
											*dirty = true;
											AyuModSettings::SetCustomFontFileWeight(
												path,
												w,
												curBld);
											(*rebuild)();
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
									crl::guard(box, [=](int w) {
										if (w != curBld) {
											*dirty = true;
											AyuModSettings::SetCustomFontFileWeight(
												path,
												curReg,
												w);
											(*rebuild)();
										}
									}));
							});
					}
					(*menu)->addAction(
						tr::ayu_ModCustomFontFilesRemove(tr::now),
						[=] {
							auto updated = AyuModSettings::CustomFontFiles();
							if (i >= 0 && i < int(updated.size())) {
								updated.erase(updated.begin() + i);
								*dirty = true;
								AyuModSettings::SetCustomFontFiles(std::move(updated));
								(*rebuild)();
							}
						});
					(*menu)->popup(QCursor::pos());
				});
			}
		}
		listWrap->resizeToWidth(st::boxWideWidth);

		box->clearButtons();
		if (*dirty) {
			box->addButton(tr::ayu_ModCustomFontFilesRestart(), [] {
				Core::Restart();
			});
		}
		box->addButton(tr::lng_close(), [=] {
			box->closeBox();
		});
		if (!files.empty()) {
			box->addLeftButton(tr::ayu_ModCustomFontFilesClear(), [=] {
				*dirty = true;
				AyuModSettings::SetCustomFontFiles({});
				(*rebuild)();
			});
		}
	};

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

	Ui::AddSkip(container);
	const auto addOpenSansBtn = container->add(
		object_ptr<Ui::SettingsButton>(
			container,
			tr::ayu_ModCustomFontFilesAddOpenSans(),
			st::settingsButtonNoIcon));
	addOpenSansBtn->setClickedCallback([=] {
		appendPaths({ u"builtin:Open Sans"_q });
	});
	const auto addSystemBtn = container->add(
		object_ptr<Ui::SettingsButton>(
			container,
			tr::ayu_ModCustomFontFilesAddSystem(),
			st::settingsButtonNoIcon));
	addSystemBtn->setClickedCallback([=] {
		const auto filter = u"Font Files (*.ttf *.otf *.ttc *.otc);;All Files (*)"_q;
		const auto paths = QFileDialog::getOpenFileNames(
			box.get(),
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
	const auto addPathBtn = container->add(
		object_ptr<Ui::SettingsButton>(
			container,
			tr::ayu_ModCustomFontFilesAddPath(),
			st::settingsButtonNoIcon));
	addPathBtn->setClickedCallback([=] {
		controller->show(Box(
			ShowAddFontPathBox,
			crl::guard(box, appendPaths)));
	});
	const auto addBtn = container->add(
		object_ptr<Ui::SettingsButton>(
			container,
			tr::ayu_ModCustomFontFilesAdd(),
			st::settingsButtonNoIcon));
	addBtn->setClickedCallback([=] {
		const auto filter = u"Font Files (*.ttf *.otf *.ttc *.otc);;All Files (*)"_q;
		FileDialog::GetOpenPaths(
			box.get(),
			tr::ayu_ModCustomFontFilesAdd(tr::now),
			filter,
			crl::guard(box, [=](FileDialog::OpenResult &&result) {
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
	Ui::AddSkip(container);
	Ui::AddDivider(container);
	Ui::AddSkip(container);

	const auto regularWeightBtn = AddButtonWithLabel(
		container,
		tr::ayu_ModCustomFontWeightRegular(),
		rpl::single(rpl::empty)
			| rpl::then(AyuModSettings::CustomFontFilesChanges())
			| rpl::map([] {
				return FormatFontWeightShort(
					AyuModSettings::CustomFontWeight());
			}),
		st::settingsButtonNoIcon);
	regularWeightBtn->setClickedCallback([=] {
		ShowFontWeightPicker(
			controller,
			tr::ayu_ModCustomFontWeightRegular(),
			AyuModSettings::CustomFontWeight(),
			crl::guard(box, [=](int weight) {
				if (weight != AyuModSettings::CustomFontWeight()) {
					*dirty = true;
					AyuModSettings::SetCustomFontWeight(weight);
					(*rebuild)();
				}
			}));
	});

	const auto boldWeightBtn = AddButtonWithLabel(
		container,
		tr::ayu_ModCustomFontWeightBold(),
		rpl::single(rpl::empty)
			| rpl::then(AyuModSettings::CustomFontFilesChanges())
			| rpl::map([] {
				return FormatFontWeightShort(
					AyuModSettings::CustomFontBoldWeight());
			}),
		st::settingsButtonNoIcon);
	boldWeightBtn->setClickedCallback([=] {
		ShowFontWeightPicker(
			controller,
			tr::ayu_ModCustomFontWeightBold(),
			AyuModSettings::CustomFontBoldWeight(),
			crl::guard(box, [=](int weight) {
				if (weight != AyuModSettings::CustomFontBoldWeight()) {
					*dirty = true;
					AyuModSettings::SetCustomFontBoldWeight(weight);
					(*rebuild)();
				}
			}));
	});

	Ui::AddSkip(container);

	(*rebuild)();
}

void BuildContent(SectionBuilder &builder) {
	const auto controller = builder.controller();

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

	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	builder.addSubsectionTitle(tr::ayu_CommentRelaySwitches());
	builder.addButton({
		.id = u"ayu/mod_twitter_fixupx_iv"_q,
		.title = tr::ayu_ModTwitterFixupxIv(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(AyuModSettings::TwitterFixupxIv()),
		.onClick = [] {
			AyuModSettings::SetTwitterFixupxIv(
				!AyuModSettings::TwitterFixupxIv());
		},
	});
	builder.addButton({
		.id = u"ayu/mod_custom_font_files"_q,
		.title = tr::ayu_ModCustomFontFiles(),
		.st = &st::settingsButtonNoIcon,
		.label = rpl::single(
			rpl::empty
		) | rpl::then(
			AyuModSettings::CustomFontFilesChanges()
		) | rpl::map([] {
			return FormatCustomFontFilesSummary(
				AyuModSettings::CustomFontFiles());
		}),
		.onClick = [=] {
			controller->show(Box(ShowCustomFontFilesBox, controller));
		},
	});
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

} // namespace Settings
