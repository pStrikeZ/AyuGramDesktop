#pragma once

#include "settings/settings_common_session.h"

namespace Settings {

class AyuScheduledRead : public Section<AyuScheduledRead> {
public:
	AyuScheduledRead(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

[[nodiscard]] Type AyuScheduledReadId();

} // namespace Settings
