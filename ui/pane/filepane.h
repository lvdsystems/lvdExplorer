#pragma once

#include "core/session/sessiondata.h"
#include "ui/customactions/customaction.h"

#include <QModelIndex>
#include <QStringList>
#include <QWidget>

class QAction;
class QCheckBox;
class QComboBox;
class QLineEdit;
class BreadcrumbBar;
class FileOpHandle;
class FileSystemModel;
class FileTreeView;

// A single browsable pane: toolbar (back/forward/up/refresh/read-only
// lock), breadcrumb, and a details view over a FileSystemModel. Arranged
// and tabbed by PaneContainer/PaneGridWidget.
class FilePane : public QWidget
{
    Q_OBJECT

public:
    explicit FilePane(QWidget *parent = nullptr);

    void navigateTo(const QString &path);
    QString currentPath() const { return m_currentPath; }
    // Like navigateTo(), but for a saved location that may be gone: opens
    // the nearest parent that still exists instead of showing an error.
    // Returns false if it had to fall back.
    bool restoreLocation(const QString &path);

    // The pane that keyboard commands, Finder results and bookmarks act on
    // is drawn with a highlighted frame.
    void setActive(bool active);
    void focusView();

    // Copies (or moves) the selection into the folder shown by destPane --
    // the two-pane "F5/F6" commands.
    void transferSelectionTo(FilePane *destPane, bool move);

    QSize minimumSizeHint() const override;

    bool isReadOnly() const { return m_readOnly; }
    void setReadOnly(bool readOnly);
    bool isBrowsingArchive() const { return m_inArchive; }

    bool calculateFolderSizes() const { return m_calculateFolderSizes; }
    void setCalculateFolderSizes(bool enabled);

    // Used by FileTreeView to implement cross-pane drag & drop (§8) without
    // routing file-system operations through QAbstractItemModel's
    // mimeData()/dropMimeData(), which assumes reordering within one model.
    QStringList selectedPaths() const;
    QStringList extractForTransfer(const QStringList &archiveEntryPaths);
    bool isDirIndex(const QModelIndex &index) const;
    QString pathForIndex(const QModelIndex &index) const;
    void handleFilesDropped(const QStringList &sourcePaths, const QString &destDir,
                             FilePane *sourcePane, bool forceCopy, bool forceMove);

    TabSessionState captureState() const;
    void applyState(const TabSessionState &state);

    void navigateToAndSelect(const QString &folderPath, const QString &targetFilePath);
    void selectPath(const QString &path);

    QString statusText() const { return m_statusText; }

    // The selected item the cursor is on (what a preview shows); empty
    // when nothing is selected.
    QString currentItemPath() const;

public slots:
    void refresh();

signals:
    void pathChanged(const QString &path);
    void statusMessage(const QString &text);
    void currentItemChanged(const QString &path);

private slots:
    void goBack();
    void goForward();
    void goUp();
    void onActivated(const QModelIndex &index);
    void onBreadcrumbPathActivated(const QString &path);
    void showContextMenu(const QPoint &pos);
    void renameSelected();
    void batchRenameSelected();
    void showChecksums();
    void onEditorClosed();
    void rememberSelection();
    void restoreSelection();
    void deleteSelected();
    void createNewFolder();
    void createNewFile(const QString &defaultName);
    void cutSelected();
    void copySelected();
    void pasteClipboard();
    void showHeaderMenu(const QPoint &pos);
    void copySelectedPaths();
    void selectByPattern();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void deleteSelection(bool permanently);
    void submitDelete(const QStringList &paths, bool permanently);
    void fitNameColumn();
    void updateFrame();
    void updateFilterFeedback();
    void updateFreeSpace();
    void showNotice(const QString &message);
    void recordForUndo(FileOpHandle *handle, bool move);
    void navigateInternal(const QString &path);
    void pushHistory(const QString &path);
    void updateNavigationActions();
    QList<QModelIndex> selectedNameIndexes() const;
    void showReadOnlyNotice(const QString &message);
    void updateStatusText();
    bool changesBlocked() const { return m_readOnly || m_inArchive; }
    void openArchiveEntry(const QString &archiveEntryPath);
    void copyArchiveEntries(const QStringList &archiveEntryPaths);
    void selectAndOfferRenameAfterScan(const QString &path);
    void launchOpenWith(const CustomAction &action, const QString &filePath);
    void extractArchivesHere(const QStringList &archivePaths);
    void extractArchivesToSubfolder(const QStringList &archivePaths);
    void createZipArchive(const QStringList &sourcePaths);
    void startExtraction(const QString &archivePath, const QString &destDir, bool askOnConflict);
    FileOpHandle *trackBackgroundJob(const QString &title);

    FileSystemModel *m_model = nullptr;
    FileTreeView *m_view = nullptr;
    BreadcrumbBar *m_breadcrumb = nullptr;
    QCheckBox *m_readOnlyCheck = nullptr;
    QCheckBox *m_calculateFolderSizesCheck = nullptr;
    QLineEdit *m_filterEdit = nullptr;
    QComboBox *m_filterModeCombo = nullptr;

    QAction *m_backAction = nullptr;
    QAction *m_forwardAction = nullptr;
    QAction *m_upAction = nullptr;
    QAction *m_refreshAction = nullptr;
    QAction *m_cutAction = nullptr;
    QAction *m_copyAction = nullptr;
    QAction *m_pasteAction = nullptr;

    QStringList m_history;
    int m_historyIndex = -1;
    QString m_currentPath;
    bool m_readOnly = false;
    bool m_inArchive = false;
    bool m_calculateFolderSizes = false;
    bool m_active = false;
    bool m_fittingNameColumn = false;
    int m_noticeGeneration = 0;
    int m_freeSpaceGeneration = 0;
    QString m_freeSpaceText;
    QString m_lastSelectPattern;
    QString m_statusText;
    // Selection captured just before a scan resets the view, restored once
    // the scan finishes so external changes don't drop what was selected.
    QStringList m_keptSelectionPaths;
    QString m_keptCurrentPath;
};
