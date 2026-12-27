#include "dusktune/widgets/headphone_section.hpp"
#include "dusktune/app_info.hpp"
#include "dusktune/dialogs/headphone_picker_dialog.hpp"
#include "dusktune/headphone_profiles.hpp"
#include "dusktune/widgets/online_views.hpp"
#include "dusktune/widgets/settings_card.hpp"
#include "dusktune/widgets/toggle_switch.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace dusktune {

HeadphoneSection::HeadphoneSection(QWidget* parent) : QWidget(parent)
{
    auto* page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);
    const SettingsCard card = AddSettingsSection(page, tr("Headphone correction"));

    m_switch = new ToggleSwitch();
    m_switch->setAccessibleName(tr("Headphone correction"));
    connect(m_switch, &QAbstractButton::toggled, this, [this](bool on) {
        if (on && m_model.isEmpty())
        {
            pick();
            refresh(); // back to off if nothing was picked
            return;
        }
        set(m_model, on);
    });
    AddSettingsRow(card, MakeSettingsRow(tr("Correct my headphones' sound"), m_switch));

    auto* row = new QWidget();
    row->setMinimumHeight(56);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(16, 8, 16, 8);
    rowLayout->setSpacing(8);
    auto* text = new QVBoxLayout();
    text->setSpacing(2);
    m_name = new QLabel();
    m_name->setTextFormat(Qt::PlainText);
    m_name->setWordWrap(true);
    text->addWidget(m_name);
    m_source = new QLabel();
    m_source->setObjectName("SettingsSubtitle");
    m_source->setTextFormat(Qt::PlainText);
    m_source->setWordWrap(true);
    text->addWidget(m_source);
    rowLayout->addLayout(text, 1);
    m_clearButton = OnlineButton(tr("Clear"));
    m_clearButton->setAccessibleName(tr("Clear the chosen headphones"));
    connect(m_clearButton, &QPushButton::clicked, this, [this]() { set(QString(), false); });
    rowLayout->addWidget(m_clearButton, 0, Qt::AlignVCenter);
    m_chooseButton = OnlineButton(QString());
    m_chooseButton->setAccessibleName(tr("Choose your headphones"));
    connect(m_chooseButton, &QPushButton::clicked, this, &HeadphoneSection::pick);
    rowLayout->addWidget(m_chooseButton, 0, Qt::AlignVCenter);
    AddSettingsRow(card, row);
    AddSettingsFooter(page, tr("Evens out your headphones' sound using measurements from the AutoEq project. "
                               "Works offline. Your own EQ still applies on top."));

    const QSettings settings = AppSettings();
    m_model = settings.value("headphoneProfile").toString();
    if (!ParseHeadphoneProfile(m_model))
    {
        m_model.clear();
    }
    m_on = !m_model.isEmpty() && settings.value("headphoneCorrectionEnabled", false).toBool();
    refresh();
}

QString HeadphoneSection::profileId() const
{
    return m_on ? m_model : QString();
}

void HeadphoneSection::setProfileId(const QString& id)
{
    const bool on = ParseHeadphoneProfile(id).has_value();
    set(on ? id : m_model, on);
}

void HeadphoneSection::set(const QString& model, bool on)
{
    const QString before = profileId();
    m_model = model;
    m_on = on && !model.isEmpty();
    QSettings settings = AppSettings();
    settings.setValue("headphoneProfile", m_model);
    settings.setValue("headphoneCorrectionEnabled", m_on);
    refresh();
    if (profileId() != before)
    {
        emit profileChanged();
    }
}

void HeadphoneSection::pick()
{
    HeadphonePickerDialog dialog(m_model, window());
    if (dialog.exec() == QDialog::Accepted)
    {
        set(dialog.chosenId(), true);
    }
}

void HeadphoneSection::refresh()
{
    const QSignalBlocker blocker(m_switch);
    m_switch->setChecked(m_on);
    m_switch->update();
    const auto profile = ParseHeadphoneProfile(m_model);
    m_name->setText(profile ? profile->name : tr("No headphones chosen"));
    m_source->setText(profile ? HeadphoneSourceLine(profile->source, profile->kind) : tr("About 8,800 models to pick from"));
    m_clearButton->setVisible(profile.has_value());
    m_chooseButton->setText(profile ? tr("Change…") : tr("Choose…"));
}

}
