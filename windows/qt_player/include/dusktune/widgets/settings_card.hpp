#pragma once

#include <QString>

class QFrame;
class QLabel;
class QVBoxLayout;
class QWidget;

namespace dusktune {

// Titled sections of rounded cards, one setting per row, like the iOS app.
struct SettingsCard
{
    QFrame* frame = nullptr;
    QVBoxLayout* rows = nullptr;
};

SettingsCard AddSettingsSection(QVBoxLayout* page, const QString& title);

void AddSettingsFooter(QVBoxLayout* page, const QString& text);

// With a hairline divider above it unless it's the first.
void AddSettingsRow(const SettingsCard& card, QWidget* row);
void SetRowVisible(QWidget* row, bool visible); // the row and its divider

// "Label .......... [trailing]", with an optional icon before it.
QWidget* MakeSettingsRow(const QString& text, QWidget* trailing, QLabel** iconOut = nullptr, QLabel** textOut = nullptr);
QLabel* MakeValueLabel();

}
