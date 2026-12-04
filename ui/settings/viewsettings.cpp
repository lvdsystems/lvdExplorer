#include "ui/settings/viewsettings.h"

#include "core/session/portablesettings.h"

#include <QSettings>

namespace {
const char *kGroup = "view";
}

ViewSettings &ViewSettings::instance()
{
    static ViewSettings settings;
    return settings;
}

ViewSettings::ViewSettings()
{
    QSettings settings = portableAwareSettings();
    settings.beginGroup(QLatin1String(kGroup));
    m_showHidden = settings.value(QStringLiteral("showHidden"), m_showHidden).toBool();
    m_fitNameColumn = settings.value(QStringLiteral("fitNameColumn"), m_fitNameColumn).toBool();
    m_keepFilterOnNavigate = settings.value(QStringLiteral("keepFilterOnNavigate"), m_keepFilterOnNavigate).toBool();
    m_verifyAfterCopy = settings.value(QStringLiteral("verifyAfterCopy"), m_verifyAfterCopy).toBool();
    m_confirmDelete = settings.value(QStringLiteral("confirmDelete"), m_confirmDelete).toBool();
}

void ViewSettings::store(const char *key, bool value)
{
    QSettings settings = portableAwareSettings();
    settings.beginGroup(QLatin1String(kGroup));
    settings.setValue(QLatin1String(key), value);
    settings.endGroup();
    emit changed();
}

void ViewSettings::setShowHidden(bool on)
{
    if (m_showHidden == on)
        return;
    m_showHidden = on;
    store("showHidden", on);
}

void ViewSettings::setFitNameColumn(bool on)
{
    if (m_fitNameColumn == on)
        return;
    m_fitNameColumn = on;
    store("fitNameColumn", on);
}

void ViewSettings::setKeepFilterOnNavigate(bool on)
{
    if (m_keepFilterOnNavigate == on)
        return;
    m_keepFilterOnNavigate = on;
    store("keepFilterOnNavigate", on);
}

void ViewSettings::setVerifyAfterCopy(bool on)
{
    if (m_verifyAfterCopy == on)
        return;
    m_verifyAfterCopy = on;
    store("verifyAfterCopy", on);
}

void ViewSettings::setConfirmDelete(bool on)
{
    if (m_confirmDelete == on)
        return;
    m_confirmDelete = on;
    store("confirmDelete", on);
}
