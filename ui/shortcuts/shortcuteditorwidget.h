#pragma once

#include "ui/shortcuts/shortcutmanager.h"

#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QWidget>

class QLabel;
class QLineEdit;
class QTableWidget;

// The keyboard-shortcut page of the Settings dialog: every shortcut in
// ShortcutManager's catalog, searchable, each with its own editor and a
// Reset button.
//
// Edits are pending until apply() -- the Settings dialog calls it on OK --
// so Cancel really cancels. A sequence already assigned to another action
// is refused on the spot, naming that action, instead of leaving two
// actions on one key.
class ShortcutEditorWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ShortcutEditorWidget(QWidget *parent = nullptr);

    // Writes the pending changes to ShortcutManager (which updates every
    // live action and persists them).
    void apply();
    bool hasPendingChanges() const;

private:
    void populate();
    void handleEdited(int row);
    void resetRow(int row);
    void resetAll();
    void applyFilter();
    void setRowSequence(int row, const QKeySequence &sequence);
    // Description of another action that `sequence` is pending for; empty
    // if it is free.
    QString conflictFor(const QString &id, const QKeySequence &sequence) const;
    void showNotice(const QString &text);

    QLineEdit *m_filterEdit = nullptr;
    QTableWidget *m_table = nullptr;
    QLabel *m_noticeLabel = nullptr;

    QList<ShortcutManager::Entry> m_entries; // row order
    QHash<QString, QKeySequence> m_pending;  // id -> sequence as edited
};
