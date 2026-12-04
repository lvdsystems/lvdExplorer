#pragma once

#include "core/session/sessiondata.h"
#include "ui/theme/thememanager.h"

#include <QMainWindow>
#include <QPointer>

class PaneContainer;
class PaneGridWidget;
class FilePane;
class FinderPanel;
class FolderTreePanel;
class OperationsPanel;
class PreviewPanel;
class QLabel;
class BookmarksPanel;
class QDockWidget;
class QAction;
class QMenu;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    // From a tab's "Open in Other Pane"; the sender is its PaneContainer.
    void openInOtherPane(const QString &path);

private:
    void setupMenus();
    void setupFinder();
    void setupBookmarks();
    void setupStatusBar();
    void setupSidePanels();
    void openDuplicateFinder();
    void openSessionManager();
    void openFolderCompare();
    void setTheme(ThemeManager::Theme theme);
    void trackFocusedPane(QWidget *previous, QWidget *now);
    SessionData captureSession() const;
    void applySession(const SessionData &data);
    void setCurrentSessionName(const QString &name);
    void loadSessionNamed(const QString &name);
    void saveSessionNamed(const QString &name);
    void saveSession();
    void saveSessionAs();
    void rebuildRecentSessionsMenu();
    void setupEditMenu();
    void watchContainers();
    FilePane *activePane() const;
    FilePane *otherPane() const;
    PaneContainer *containerOf(FilePane *pane) const;
    void transferToOtherPane(bool move);
    void performUndo();
    void refreshAllPanes();
    void updateUndoAction();

    PaneGridWidget *m_grid = nullptr;
    QDockWidget *m_finderDock = nullptr;
    FinderPanel *m_finderPanel = nullptr;
    QDockWidget *m_bookmarksDock = nullptr;
    BookmarksPanel *m_bookmarksPanel = nullptr;
    QDockWidget *m_folderTreeDock = nullptr;
    FolderTreePanel *m_folderTreePanel = nullptr;
    QDockWidget *m_previewDock = nullptr;
    PreviewPanel *m_previewPanel = nullptr;
    QDockWidget *m_operationsDock = nullptr;
    OperationsPanel *m_operationsPanel = nullptr;
    QLabel *m_operationsLabel = nullptr;
    QPointer<FilePane> m_lastFocusedPane;
    QPointer<FilePane> m_secondLastFocusedPane;

    QString m_currentSessionName;
    QMenu *m_sessionMenu = nullptr;
    QAction *m_manageSessionsAction = nullptr;
    QList<QAction *> m_recentSessionActions;
    QAction *m_undoAction = nullptr;
};
