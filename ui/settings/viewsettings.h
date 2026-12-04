#pragma once

#include <QObject>

// App-wide view preferences that every pane follows (as opposed to the
// per-tab state a session stores). A singleton with a changed() signal so a
// toggle in the View menu or the Settings dialog reaches every open pane
// without threading a pointer through the whole widget tree -- same
// pragmatic choice as BookmarkManager and ShortcutManager. Persisted
// through portableAwareSettings().
class ViewSettings : public QObject
{
    Q_OBJECT

public:
    static ViewSettings &instance();

    // Hidden and system entries listed (dimmed) rather than left out. Off
    // by default, like Explorer and Nautilus. Display only: copy, move,
    // zip, search and folder sizes always include hidden entries.
    bool showHidden() const { return m_showHidden; }
    void setShowHidden(bool on);

    // The Name column takes whatever width the other columns leave, so the
    // list always fills the pane without a horizontal scrollbar.
    bool fitNameColumn() const { return m_fitNameColumn; }
    void setFitNameColumn(bool on);

    // The filter box keeps its text when the pane navigates elsewhere.
    bool keepFilterOnNavigate() const { return m_keepFilterOnNavigate; }
    void setKeepFilterOnNavigate(bool on);

    // After a copy or a cross-volume move, re-read both sides and compare
    // their checksums before reporting success (and before a move deletes
    // its source). Slower: every byte is read twice more.
    bool verifyAfterCopy() const { return m_verifyAfterCopy; }
    void setVerifyAfterCopy(bool on);

    // Deleting asks for confirmation first.
    bool confirmDelete() const { return m_confirmDelete; }
    void setConfirmDelete(bool on);

signals:
    void changed();

private:
    ViewSettings();
    void store(const char *key, bool value);

    bool m_showHidden = false;
    bool m_fitNameColumn = true;
    bool m_keepFilterOnNavigate = false;
    bool m_verifyAfterCopy = false;
    bool m_confirmDelete = true;
};
