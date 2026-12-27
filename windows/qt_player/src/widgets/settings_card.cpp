#include "dusktune/widgets/settings_card.hpp"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>
#include <QVariant>

namespace dusktune {

SettingsCard AddSettingsSection(QVBoxLayout* page, const QString& title)
{
    auto* heading = new QLabel(title);
    heading->setObjectName("SettingsSectionTitle");
    page->addWidget(heading);

    SettingsCard card;
    card.frame = new QFrame();
    card.frame->setObjectName("SettingsCard");
    card.rows = new QVBoxLayout(card.frame);
    card.rows->setContentsMargins(0, 4, 0, 4);
    card.rows->setSpacing(0);
    page->addWidget(card.frame);
    return card;
}

void AddSettingsFooter(QVBoxLayout* page, const QString& text)
{
    auto* footer = new QLabel(text);
    footer->setObjectName("SettingsFooter");
    footer->setWordWrap(true);
    page->addWidget(footer);
}

void AddSettingsRow(const SettingsCard& card, QWidget* row)
{
    if (card.rows->count() > 0)
    {
        auto* divider = new QFrame();
        divider->setObjectName("SettingsDivider");
        auto* dividerWrap = new QWidget();
        auto* dividerLayout = new QHBoxLayout(dividerWrap);
        dividerLayout->setContentsMargins(16, 0, 16, 0);
        dividerLayout->addWidget(divider);
        // SetRowVisible() hides it together with its row.
        row->setProperty("divider", QVariant::fromValue(static_cast<QObject*>(dividerWrap)));
        card.rows->addWidget(dividerWrap);
    }
    card.rows->addWidget(row);
}

void SetRowVisible(QWidget* row, bool visible)
{
    row->setVisible(visible);
    if (auto* divider = qobject_cast<QWidget*>(row->property("divider").value<QObject*>()))
    {
        divider->setVisible(visible);
    }
}

QWidget* MakeSettingsRow(const QString& text, QWidget* trailing, QLabel** iconOut, QLabel** textOut)
{
    auto* row = new QWidget();
    row->setMinimumHeight(46);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(16, 8, 16, 8);
    layout->setSpacing(12);
    if (iconOut)
    {
        *iconOut = new QLabel();
        (*iconOut)->setFixedSize(20, 20);
        layout->addWidget(*iconOut);
    }
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    layout->addWidget(label, 1);
    if (textOut)
    {
        *textOut = label;
    }
    if (trailing)
    {
        if (trailing->accessibleName().isEmpty() && !qobject_cast<QLabel*>(trailing))
        {
            trailing->setAccessibleName(text);
        }
        layout->addWidget(trailing, 0, Qt::AlignVCenter);
    }
    return row;
}

QLabel* MakeValueLabel()
{
    auto* label = new QLabel("0");
    label->setObjectName("SettingsValue");
    return label;
}

}
