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
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtCore/QFileInfo>
#include <QtGui/QCursor>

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

void ShowCustomFontFilesBox(not_null<Ui::GenericBox*> box) {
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
				const auto title = QString::number(i + 1)
					+ u". "_q
					+ QFileInfo(path).fileName();
				const auto family = AyuModSettings::InspectCustomFontFile(path);
				const auto label = family.isEmpty()
					? tr::ayu_ModCustomFontFilesMissing(tr::now)
					: family;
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

	Ui::AddSkip(container);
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
				auto updated = AyuModSettings::CustomFontFiles();
				auto added = false;
				for (const auto &path : result.paths) {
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
			controller->show(Box(ShowCustomFontFilesBox));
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
