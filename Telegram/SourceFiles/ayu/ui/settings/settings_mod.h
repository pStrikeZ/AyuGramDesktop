#pragma once

#include "settings/settings_common_session.h"

namespace Settings {

class AyuMod : public Section<AyuMod> {
public:
	AyuMod(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

[[nodiscard]] Type AyuModId();

class AyuCustomFonts : public Section<AyuCustomFonts> {
public:
	AyuCustomFonts(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

[[nodiscard]] Type AyuCustomFontsId();

class AyuFixEmbedPlus : public Section<AyuFixEmbedPlus> {
public:
	AyuFixEmbedPlus(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

[[nodiscard]] Type AyuFixEmbedPlusId();

class AyuComposeBar : public Section<AyuComposeBar> {
public:
	AyuComposeBar(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

[[nodiscard]] Type AyuComposeBarId();

} // namespace Settings
