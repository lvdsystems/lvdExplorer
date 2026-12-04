#include "ui/dialogs/settingsdialog.h"

#include "ui/settings/viewsettings.h"
#include "ui/shortcuts/shortcuteditorwidget.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QLabel>
#include <QTabWidget>
#include <QVBoxLayout>

SettingsDialog::SettingsDialog(Page initialPage, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Settings"));
    resize(600, 520);
    const ViewSettings &settings = ViewSettings::instance();

    auto *generalPage = new QWidget(this);
    auto *viewGroup = new QGroupBox(tr("View"), generalPage);
    m_showHidden = new QCheckBox(tr("Show hidden and system files"), viewGroup);
    m_showHidden->setChecked(settings.showHidden());
    m_fitNameColumn = new QCheckBox(tr("Fit the Name column to the pane width"), viewGroup);
    m_fitNameColumn->setChecked(settings.fitNameColumn());
    m_keepFilter = new QCheckBox(tr("Keep the filter text when changing folder"), viewGroup);
    m_keepFilter->setChecked(settings.keepFilterOnNavigate());
    auto *viewLayout = new QVBoxLayout(viewGroup);
    viewLayout->addWidget(m_showHidden);
    viewLayout->addWidget(m_fitNameColumn);
    viewLayout->addWidget(m_keepFilter);

    auto *opsGroup = new QGroupBox(tr("File operations"), generalPage);
    m_confirmDelete = new QCheckBox(tr("Ask before moving items to the Trash"), opsGroup);
    m_confirmDelete->setChecked(settings.confirmDelete());
    auto *confirmNote = new QLabel(tr("Permanent deletion always asks."), opsGroup);
    confirmNote->setEnabled(false);
    confirmNote->setIndent(20);
    m_verifyAfterCopy = new QCheckBox(tr("Verify files after copying"), opsGroup);
    m_verifyAfterCopy->setChecked(settings.verifyAfterCopy());
    auto *verifyNote = new QLabel(
        tr("Each copied file is read back and compared with its original. Safer, but copies take about twice as "
           "long. A move across drives only deletes the original after its copy has verified."),
        opsGroup);
    verifyNote->setWordWrap(true);
    verifyNote->setEnabled(false);
    verifyNote->setIndent(20);
    auto *opsLayout = new QVBoxLayout(opsGroup);
    opsLayout->addWidget(m_confirmDelete);
    opsLayout->addWidget(confirmNote);
    opsLayout->addWidget(m_verifyAfterCopy);
    opsLayout->addWidget(verifyNote);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &SettingsDialog::reject);

    auto *generalLayout = new QVBoxLayout(generalPage);
    generalLayout->addWidget(viewGroup);
    generalLayout->addWidget(opsGroup);
    generalLayout->addStretch(1);

    m_shortcuts = new ShortcutEditorWidget(this);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(generalPage, tr("General"));
    m_tabs->addTab(m_shortcuts, tr("Keyboard Shortcuts"));
    m_tabs->setCurrentIndex(initialPage == Page::Shortcuts ? 1 : 0);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs, 1);
    layout->addWidget(buttons);
}

void SettingsDialog::accept()
{
    ViewSettings &settings = ViewSettings::instance();
    settings.setShowHidden(m_showHidden->isChecked());
    settings.setFitNameColumn(m_fitNameColumn->isChecked());
    settings.setKeepFilterOnNavigate(m_keepFilter->isChecked());
    settings.setConfirmDelete(m_confirmDelete->isChecked());
    settings.setVerifyAfterCopy(m_verifyAfterCopy->isChecked());
    m_shortcuts->apply();
    QDialog::accept();
}
