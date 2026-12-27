#include "dusktune/limiter_settings.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/limiter.hpp"
#include "dusktune/translations.hpp"
#include "dusktune/widgets/settings_card.hpp"
#include "dusktune/widgets/toggle_switch.hpp"

#include <QSettings>

namespace dusktune {

void AddLimiterCard(QVBoxLayout* page, Limiter& limiter)
{
    const QSettings settings = AppSettings();
    limiter.setEnabled(settings.value("limiterEnabled", true).toBool());

    auto* toggle = new ToggleSwitch();
    toggle->setAccessibleName(Tr("Prevent crackling"));
    toggle->setChecked(limiter.isEnabled());
    QObject::connect(toggle, &QAbstractButton::toggled, toggle, [&limiter](bool on) {
        limiter.setEnabled(on);
        AppSettings().setValue("limiterEnabled", on);
    });

    const SettingsCard card = AddSettingsSection(page, Tr("Limiter"));
    AddSettingsRow(card, MakeSettingsRow(Tr("Prevent crackling"), toggle));
    AddSettingsFooter(page, Tr(
        "Turns loud peaks down smoothly instead of letting them crackle. Useful with volume above 100%, "
        "the equalizer and other effects."));
}

}
