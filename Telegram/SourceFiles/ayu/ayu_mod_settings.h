#pragma once

#include <QtCore/QString>
#include <vector>

#include "rpl/producer.h"

namespace AyuModSettings {

[[nodiscard]] bool TwitterFixupxIv();
void SetTwitterFixupxIv(bool enabled);

[[nodiscard]] std::vector<QString> CustomFontFiles();
void SetCustomFontFiles(std::vector<QString> files);
[[nodiscard]] rpl::producer<> CustomFontFilesChanges();
[[nodiscard]] QString ApplyCustomFontFiles();
[[nodiscard]] QString InspectCustomFontFile(const QString &path);

[[nodiscard]] int CustomFontWeight();
void SetCustomFontWeight(int weight);
[[nodiscard]] int CustomFontBoldWeight();
void SetCustomFontBoldWeight(int weight);

[[nodiscard]] std::pair<int, int> CustomFontFileWeight(const QString &path);
void SetCustomFontFileWeight(const QString &path, int regularWeight, int boldWeight);

} // namespace AyuModSettings
