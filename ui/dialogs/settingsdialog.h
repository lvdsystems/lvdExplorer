#pragma once

#include <QDialog>

class QCheckBox;
class QTabWidget;
class ShortcutEditorWidget;

// The app's preferences in one place: the app-wide toggles of ViewSettings
// on the General page, the keyboard shortcuts on their own page. Nothing
// changes until OK.
class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    enum class Page { General, Shortcuts };

    explicit SettingsDialog(Page initialPage = Page::General, QWidget *parent = nullptr);

    void accept() override;

private:
    QTabWidget *m_tabs = nullptr;
    QCheckBox *m_showHidden = nullptr;
    QCheckBox *m_fitNameColumn = nullptr;
    QCheckBox *m_keepFilter = nullptr;
    QCheckBox *m_confirmDelete = nullptr;
    QCheckBox *m_verifyAfterCopy = nullptr;
    ShortcutEditorWidget *m_shortcuts = nullptr;
};
