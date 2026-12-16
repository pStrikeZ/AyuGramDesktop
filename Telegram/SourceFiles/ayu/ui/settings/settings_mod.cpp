#include "ayu/ui/settings/settings_mod.h"

#include "ayu/ayu_mod_settings.h"
#include "ayu/ui/settings/settings_comment_relay.h"
#include "ayu/ui/settings/settings_main.h"
#include "ayu/ui/settings/settings_scheduled_read.h"
#include "lang/lang_keys.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/vertical_list.h"
#include "ui/wrap/vertical_layout.h"

namespace Settings {

using namespace Builder;

namespace {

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
