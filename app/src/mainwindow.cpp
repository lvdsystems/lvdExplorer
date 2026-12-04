#include "mainwindow.h"

#include "core/ops/fileophandle.h"
#include "core/ops/fileoprequest.h"
#include "core/ops/opsengine.h"
#include "core/session/sessionmanager.h"
#include "ui/bookmarks/bookmarkmanager.h"
#include "ui/bookmarks/bookmarkspanel.h"
#include "ui/dialogs/aboutdialog.h"
#include "ui/dialogs/customactionsdialog.h"
#include "ui/dialogs/duplicatesdialog.h"
#include "ui/dialogs/foldercomparedialog.h"
#include "ui/dialogs/progressdialog.h"
#include "ui/dialogs/sessionmanagerdialog.h"
#include "ui/dialogs/settingsdialog.h"
#include "ui/finder/finderpanel.h"
#include "ui/pane/filepane.h"
#include "ui/pane/panecontainer.h"
#include "ui/pane/panegridwidget.h"
#include "ui/panels/foldertreepanel.h"
#include "ui/panels/operationspanel.h"
#include "ui/panels/previewpanel.h"
#include "ui/resources/iconfactory.h"
#include "ui/settings/viewsettings.h"
#include "ui/shortcuts/shortcutmanager.h"
#include "ui/undo/undomanager.h"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
#include <QHash>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setCurrentSessionName(QString());
    resize(1200, 800);

    m_grid = new PaneGridWidget(this);
    setCentralWidget(m_grid);

    setupFinder();
    setupBookmarks();
    setupSidePanels();
    setupMenus();
    setupStatusBar();
    watchContainers();

    connect(qApp, &QApplication::focusChanged, this, &MainWindow::trackFocusedPane);

    // Restore whichever named session was last active on launch, unless
    // the user asked for a blank start (--new-session). Session saving is
    // manual only (Save Session/Save Current As...) -- this just reopens
    // that same named session's own last explicitly-saved content, not an
    // automatic snapshot of how things looked at the previous close.
    const bool startBlank = QCoreApplication::arguments().contains(QStringLiteral("--new-session"));
    if (!startBlank) {
        const QString lastName = SessionManager::lastSessionName();
        SessionData data;
        if (!lastName.isEmpty() && SessionManager::load(lastName, data)) {
            applySession(data);
            setCurrentSessionName(lastName);
        }
    }

    // Focus hasn't settled anywhere yet at construction time, so the first
    // status-bar text is filled in once the event loop actually starts.
    // Falls back to the first pane in the grid if OS focus tracking hasn't
    // landed on one yet (e.g. nothing has been clicked), so the status bar
    // never sits on the placeholder "Ready" text longer than a frame.
    QTimer::singleShot(0, this, [this] {
        trackFocusedPane(nullptr, QApplication::focusWidget());
        if (!m_lastFocusedPane) {
            if (auto *pane = m_grid->findChild<FilePane *>())
                trackFocusedPane(nullptr, pane);
        }
    });
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    // Saving is manual only (Save Session/Save Current As...) -- closing
    // never saves (or asks to save) window/pane state. The only thing
    // remembered here is *which* named session was active, if any, purely
    // so the next launch reopens that same session by name.
    // A copy or move still running would be cut off wherever it happens
    // to be. Nothing is lost by that (a move only deletes what it has
    // verified), but it is the user's call, not a side effect of closing.
    if (OpsEngine::instance().isBusy()) {
        const auto answer = QMessageBox::question(
            this, tr("lvdExplorer"),
            tr("A file operation is still running. Quit anyway? The operation will stop where it is."),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            event->ignore();
            return;
        }
        OpsEngine::instance().cancelAll();
    }

    SessionManager::setLastSessionName(m_currentSessionName);
    QMainWindow::closeEvent(event);
}

void MainWindow::setupFinder()
{
    m_finderPanel = new FinderPanel(this);
    connect(m_finderPanel, &FinderPanel::resultActivated, this, [this](const QString &folder, const QString &file) {
        FilePane *target = m_lastFocusedPane;
        if (!target) {
            // Fall back to whichever pane is currently on top, so the
            // Finder is still useful before the user has clicked into any
            // pane yet.
            target = m_grid->findChild<FilePane *>();
        }
        if (target)
            target->navigateToAndSelect(folder, file);
    });

    m_finderDock = new QDockWidget(tr("Find Files"), this);
    m_finderDock->setObjectName(QStringLiteral("FinderDock"));
    m_finderDock->setWidget(m_finderPanel);
    m_finderDock->setVisible(false);
    addDockWidget(Qt::RightDockWidgetArea, m_finderDock);
}

void MainWindow::setupBookmarks()
{
    m_bookmarksPanel = new BookmarksPanel(this);
    connect(m_bookmarksPanel, &BookmarksPanel::bookmarkActivated, this, [this](const QString &path) {
        FilePane *target = m_lastFocusedPane;
        if (!target)
            target = m_grid->findChild<FilePane *>();
        if (target)
            target->navigateTo(path);
    });

    // Default hidden (per the panel's own doc comment): most users won't
    // have any bookmarks yet on first launch, so this dock would otherwise
    // just be empty chrome.
    m_bookmarksDock = new QDockWidget(tr("Bookmarks"), this);
    m_bookmarksDock->setObjectName(QStringLiteral("BookmarksDock"));
    m_bookmarksDock->setWidget(m_bookmarksPanel);
    m_bookmarksDock->setVisible(false);
    addDockWidget(Qt::LeftDockWidgetArea, m_bookmarksDock);
}

// The folder tree, the preview and the operations list. All three start
// hidden: they are opt-in (View menu), and whether they are open is part of
// the window state a session saves.
void MainWindow::setupSidePanels()
{
    m_folderTreePanel = new FolderTreePanel(this);
    connect(m_folderTreePanel, &FolderTreePanel::folderActivated, this, [this](const QString &path) {
        if (FilePane *target = activePane()) {
            if (QDir::cleanPath(target->currentPath()) != QDir::cleanPath(path))
                target->navigateTo(path);
        }
    });
    m_folderTreeDock = new QDockWidget(tr("Folders"), this);
    m_folderTreeDock->setObjectName(QStringLiteral("FolderTreeDock"));
    m_folderTreeDock->setWidget(m_folderTreePanel);
    m_folderTreeDock->setVisible(false);
    addDockWidget(Qt::LeftDockWidgetArea, m_folderTreeDock);

    m_previewPanel = new PreviewPanel(this);
    m_previewDock = new QDockWidget(tr("Preview"), this);
    m_previewDock->setObjectName(QStringLiteral("PreviewDock"));
    m_previewDock->setWidget(m_previewPanel);
    m_previewDock->setVisible(false);
    addDockWidget(Qt::RightDockWidgetArea, m_previewDock);

    m_operationsPanel = new OperationsPanel(this);
    m_operationsDock = new QDockWidget(tr("Operations"), this);
    m_operationsDock->setObjectName(QStringLiteral("OperationsDock"));
    m_operationsDock->setWidget(m_operationsPanel);
    m_operationsDock->setVisible(false);
    addDockWidget(Qt::BottomDockWidgetArea, m_operationsDock);
}

void MainWindow::setupStatusBar()
{
    statusBar()->showMessage(tr("Ready"));

    // Always-visible count of what is running in the background, so a
    // queued job is not forgotten once its progress dialog is closed or
    // buried.
    m_operationsLabel = new QLabel(this);
    statusBar()->addPermanentWidget(m_operationsLabel);
    connect(m_operationsPanel, &OperationsPanel::activeCountChanged, this, [this](int count) {
        m_operationsLabel->setText(count > 0 ? tr("%n operation(s) running", nullptr, count) : QString());
    });
}

void MainWindow::openDuplicateFinder()
{
    FilePane *pane = activePane();
    const QString folder = pane && !pane->isBrowsingArchive() ? pane->currentPath() : QString();
    auto *dialog = new DuplicatesDialog(folder, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &DuplicatesDialog::showInPaneRequested, this, [this](const QString &folderPath, const QString &file) {
        if (FilePane *target = activePane())
            target->navigateToAndSelect(folderPath, file);
    });
    connect(dialog, &QObject::destroyed, this, &MainWindow::refreshAllPanes);
    dialog->show();
}

void MainWindow::trackFocusedPane(QWidget *, QWidget *now)
{
    for (QWidget *w = now; w; w = w->parentWidget()) {
        if (auto *pane = qobject_cast<FilePane *>(w)) {
            if (pane != m_lastFocusedPane) {
                if (m_lastFocusedPane) {
                    m_secondLastFocusedPane = m_lastFocusedPane;
                    disconnect(m_lastFocusedPane, &FilePane::statusMessage, this, nullptr);
                    disconnect(m_lastFocusedPane, &FilePane::pathChanged, this, nullptr);
                    disconnect(m_lastFocusedPane, &FilePane::currentItemChanged, this, nullptr);
                    m_lastFocusedPane->setActive(false);
                }
                m_lastFocusedPane = pane;
                pane->setActive(true);
                connect(pane, &FilePane::statusMessage, this,
                        [this](const QString &text) { statusBar()->showMessage(text); });
                statusBar()->showMessage(pane->statusText());
                // The folder tree and the preview follow whichever pane is
                // active.
                connect(pane, &FilePane::pathChanged, this,
                        [this](const QString &path) { m_folderTreePanel->setCurrentPath(path); });
                connect(pane, &FilePane::currentItemChanged, this,
                        [this](const QString &path) { m_previewPanel->setPath(path); });
                m_folderTreePanel->setCurrentPath(pane->currentPath());
                m_previewPanel->setPath(pane->currentItemPath());
            }
            return;
        }
    }
}

void MainWindow::openFolderCompare()
{
    const QString folderA = m_lastFocusedPane ? m_lastFocusedPane->currentPath() : QString();
    const QString folderB = m_secondLastFocusedPane ? m_secondLastFocusedPane->currentPath() : QString();

    auto *dialog = new FolderCompareDialog(folderA, folderB, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setReadOnlySides(m_lastFocusedPane && m_lastFocusedPane->isReadOnly(),
                             m_secondLastFocusedPane && m_secondLastFocusedPane->isReadOnly());
    // It may have copied files into either folder.
    connect(dialog, &QObject::destroyed, this, &MainWindow::refreshAllPanes);
    dialog->show();
}

void MainWindow::setTheme(ThemeManager::Theme theme)
{
    ThemeManager::apply(theme);
    ThemeManager::save(theme);
}

void MainWindow::setupMenus()
{
    QAction *findFilesAction = m_finderDock->toggleViewAction();
    findFilesAction->setText(tr("&Find Files..."));
    findFilesAction->setIcon(IconFactory::search());
    ShortcutManager::instance().registerAction(findFilesAction, QStringLiteral("app.findFiles"), tr("Find Files"),
                                                QKeySequence::Find); // Ctrl+F
    connect(findFilesAction, &QAction::toggled, this, [this](bool visible) {
        if (visible)
            m_finderPanel->setInitialRoot(m_lastFocusedPane ? m_lastFocusedPane->currentPath() : QString());
    });

    QAction *bookmarksAction = m_bookmarksDock->toggleViewAction();
    bookmarksAction->setText(tr("&Bookmarks"));
    bookmarksAction->setIcon(IconFactory::bookmark());
    ShortcutManager::instance().registerAction(bookmarksAction, QStringLiteral("app.bookmarks"), tr("Bookmarks"),
                                                QKeySequence(Qt::CTRL | Qt::Key_B));

    QAction *compareFoldersAction = new QAction(IconFactory::compareFolders(), tr("&Compare Folders..."), this);
    connect(compareFoldersAction, &QAction::triggered, this, &MainWindow::openFolderCompare);

    m_manageSessionsAction = new QAction(IconFactory::sessions(), tr("&Sessions..."), this);
    ShortcutManager::instance().registerAction(m_manageSessionsAction, QStringLiteral("app.sessions"), tr("Sessions"),
                                                QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S));
    connect(m_manageSessionsAction, &QAction::triggered, this, &MainWindow::openSessionManager);

    QAction *saveSessionAction = new QAction(tr("Sa&ve Session"), this);
    connect(saveSessionAction, &QAction::triggered, this, &MainWindow::saveSession);

    QAction *saveSessionAsAction = new QAction(tr("Save Current &As..."), this);
    connect(saveSessionAsAction, &QAction::triggered, this, &MainWindow::saveSessionAs);

    QAction *duplicatesAction = new QAction(tr("Find &Duplicate Files..."), this);
    connect(duplicatesAction, &QAction::triggered, this, &MainWindow::openDuplicateFinder);

    QAction *settingsAction = new QAction(tr("&Settings..."), this);
    settingsAction->setMenuRole(QAction::PreferencesRole);
    connect(settingsAction, &QAction::triggered, this, [this] {
        SettingsDialog dialog(SettingsDialog::Page::General, this);
        dialog.exec();
    });

    QAction *folderTreeAction = m_folderTreeDock->toggleViewAction();
    folderTreeAction->setText(tr("&Folder Tree"));
    ShortcutManager::instance().registerAction(folderTreeAction, QStringLiteral("view.folderTree"),
                                                tr("View: Folder Tree"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
    QAction *previewAction = m_previewDock->toggleViewAction();
    previewAction->setText(tr("&Preview"));
    ShortcutManager::instance().registerAction(previewAction, QStringLiteral("view.preview"), tr("View: Preview"),
                                                QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
    QAction *operationsAction = m_operationsDock->toggleViewAction();
    operationsAction->setText(tr("&Operations"));
    ShortcutManager::instance().registerAction(operationsAction, QStringLiteral("view.operations"),
                                                tr("View: Operations"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));

    QAction *shortcutsAction = new QAction(tr("&Keyboard Shortcuts..."), this);
    connect(shortcutsAction, &QAction::triggered, this, [this] {
        // The shortcuts live in the Settings dialog; this entry is the
        // direct way to that page.
        SettingsDialog dialog(SettingsDialog::Page::Shortcuts, this);
        dialog.exec();
    });

    QAction *customActionsAction = new QAction(tr("&Custom Actions..."), this);
    connect(customActionsAction, &QAction::triggered, this, [this] {
        auto *dialog = new CustomActionsDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->show();
    });

    // Pane layout actions are created here (before the toolbar) so the
    // *same* QAction instances can be added to both the toolbar and the
    // View menu -- one flips, the other follows, with no separate
    // checked-state bookkeeping needed.
    QAction *onePane = new QAction(IconFactory::layoutOnePane(), tr("&1 Pane"), this);
    QAction *twoPanesSide = new QAction(IconFactory::layoutTwoPanesHorizontal(), tr("&2 Panes (Commander)"), this);
    QAction *twoPanesStacked = new QAction(IconFactory::layoutTwoPanesVertical(), tr("2 Panes (&Stacked)"), this);
    QAction *fourPanes = new QAction(IconFactory::layoutFourPanes(), tr("&4 Panes"), this);

    ShortcutManager::instance().registerAction(onePane, QStringLiteral("view.onePane"), tr("View: 1 Pane"),
                                                QKeySequence(Qt::CTRL | Qt::Key_1));
    ShortcutManager::instance().registerAction(twoPanesSide, QStringLiteral("view.twoPanesCommander"),
                                                tr("View: 2 Panes (Commander)"), QKeySequence(Qt::CTRL | Qt::Key_2));
    ShortcutManager::instance().registerAction(twoPanesStacked, QStringLiteral("view.twoPanesStacked"),
                                                tr("View: 2 Panes (Stacked)"), QKeySequence(Qt::CTRL | Qt::Key_3));
    ShortcutManager::instance().registerAction(fourPanes, QStringLiteral("view.fourPanes"), tr("View: 4 Panes"),
                                                QKeySequence(Qt::CTRL | Qt::Key_4));

    connect(onePane, &QAction::triggered, this,
            [this] {
                m_grid->setLayoutMode(GridLayoutMode::OnePane);
                watchContainers();
            });
    connect(twoPanesSide, &QAction::triggered, this,
            [this] {
                m_grid->setLayoutMode(GridLayoutMode::TwoPanesHorizontal);
                watchContainers();
            });
    connect(twoPanesStacked, &QAction::triggered, this,
            [this] {
                m_grid->setLayoutMode(GridLayoutMode::TwoPanesVertical);
                watchContainers();
            });
    connect(fourPanes, &QAction::triggered, this,
            [this] {
                m_grid->setLayoutMode(GridLayoutMode::FourPanes);
                watchContainers();
            });

    auto *toolBar = addToolBar(tr("Main"));
    toolBar->setObjectName(QStringLiteral("MainToolBar"));
    toolBar->setIconSize(QSize(18, 18));
    // Quick layout switcher: 1 / 2 (Commander-style side-by-side) / 4 --
    // the most frequently used three, one click away. 2-stacked stays a
    // View-menu-only option rather than crowding the toolbar further.
    toolBar->addAction(onePane);
    toolBar->addAction(twoPanesSide);
    toolBar->addAction(fourPanes);
    toolBar->addSeparator();
    toolBar->addAction(findFilesAction);
    toolBar->addAction(bookmarksAction);
    toolBar->addAction(compareFoldersAction);
    toolBar->addAction(m_manageSessionsAction);

    setupEditMenu();

    QMenu *toolsMenu = menuBar()->addMenu(tr("&Tools"));
    toolsMenu->addAction(findFilesAction);
    toolsMenu->addAction(compareFoldersAction);
    toolsMenu->addAction(duplicatesAction);
    toolsMenu->addSeparator();
    toolsMenu->addAction(shortcutsAction);
    toolsMenu->addAction(customActionsAction);
    toolsMenu->addSeparator();
    toolsMenu->addAction(settingsAction);

    QMenu *viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->addAction(onePane);
    viewMenu->addAction(twoPanesSide);
    viewMenu->addAction(twoPanesStacked);
    viewMenu->addAction(fourPanes);
    viewMenu->addSeparator();
    viewMenu->addAction(bookmarksAction);
    viewMenu->addAction(folderTreeAction);
    viewMenu->addAction(previewAction);
    viewMenu->addAction(operationsAction);
    viewMenu->addSeparator();

    QAction *showHiddenAction = viewMenu->addAction(tr("Show &Hidden Files"));
    showHiddenAction->setCheckable(true);
    showHiddenAction->setChecked(ViewSettings::instance().showHidden());
    ShortcutManager::instance().registerAction(showHiddenAction, QStringLiteral("view.showHidden"),
                                                tr("View: Show Hidden Files"), QKeySequence(Qt::CTRL | Qt::Key_H));
    connect(showHiddenAction, &QAction::toggled, &ViewSettings::instance(), &ViewSettings::setShowHidden);

    QAction *fitNameAction = viewMenu->addAction(tr("&Fit Name Column to Pane Width"));
    fitNameAction->setCheckable(true);
    fitNameAction->setChecked(ViewSettings::instance().fitNameColumn());
    connect(fitNameAction, &QAction::toggled, &ViewSettings::instance(), &ViewSettings::setFitNameColumn);

    QAction *keepFilterAction = viewMenu->addAction(tr("&Keep Filter When Changing Folder"));
    keepFilterAction->setCheckable(true);
    keepFilterAction->setChecked(ViewSettings::instance().keepFilterOnNavigate());
    connect(keepFilterAction, &QAction::toggled, &ViewSettings::instance(), &ViewSettings::setKeepFilterOnNavigate);

    // The same settings can be changed from the Settings dialog; keep the
    // menu's check marks in step.
    connect(&ViewSettings::instance(), &ViewSettings::changed, this, [showHiddenAction, fitNameAction, keepFilterAction] {
        showHiddenAction->setChecked(ViewSettings::instance().showHidden());
        fitNameAction->setChecked(ViewSettings::instance().fitNameColumn());
        keepFilterAction->setChecked(ViewSettings::instance().keepFilterOnNavigate());
    });

    QMenu *themeMenu = viewMenu->addMenu(tr("&Theme"));
    auto *themeGroup = new QActionGroup(this);
    themeGroup->setExclusive(true);

    QAction *systemTheme = themeMenu->addAction(tr("&System Default"));
    QAction *lightTheme = themeMenu->addAction(tr("&Light"));
    QAction *darkTheme = themeMenu->addAction(tr("&Dark"));
    for (QAction *action : {systemTheme, lightTheme, darkTheme}) {
        action->setCheckable(true);
        themeGroup->addAction(action);
    }

    connect(systemTheme, &QAction::triggered, this, [this] { setTheme(ThemeManager::Theme::System); });
    connect(lightTheme, &QAction::triggered, this, [this] { setTheme(ThemeManager::Theme::Light); });
    connect(darkTheme, &QAction::triggered, this, [this] { setTheme(ThemeManager::Theme::Dark); });

    switch (ThemeManager::loadSaved()) {
    case ThemeManager::Theme::Light:
        lightTheme->setChecked(true);
        break;
    case ThemeManager::Theme::Dark:
        darkTheme->setChecked(true);
        break;
    case ThemeManager::Theme::System:
    default:
        systemTheme->setChecked(true);
        break;
    }

    m_sessionMenu = menuBar()->addMenu(tr("&Session"));
    m_sessionMenu->addAction(saveSessionAction);
    m_sessionMenu->addAction(saveSessionAsAction);
    m_sessionMenu->addSeparator();
    m_sessionMenu->addAction(m_manageSessionsAction);
    rebuildRecentSessionsMenu();

    QMenu *helpMenu = menuBar()->addMenu(tr("&Help"));
    QAction *aboutAction = helpMenu->addAction(tr("&About lvdExplorer..."));
    connect(aboutAction, &QAction::triggered, this, [this] {
        AboutDialog dialog(this);
        dialog.exec();
    });
}

void MainWindow::setupEditMenu()
{
    QMenu *editMenu = menuBar()->addMenu(tr("&Edit"));

    m_undoAction = editMenu->addAction(tr("&Undo"));
    ShortcutManager::instance().registerAction(m_undoAction, QStringLiteral("edit.undo"), tr("Edit: Undo"),
                                                QKeySequence::Undo);
    connect(m_undoAction, &QAction::triggered, this, &MainWindow::performUndo);
    connect(&UndoManager::instance(), &UndoManager::changed, this, &MainWindow::updateUndoAction);
    updateUndoAction();
    editMenu->addSeparator();

    // F5 is Refresh here (as in Explorer), so the two-pane commands take
    // Ctrl+F5/Ctrl+F6 by default; both can be reassigned.
    QAction *copyToOther = editMenu->addAction(tr("&Copy to Other Pane"));
    ShortcutManager::instance().registerAction(copyToOther, QStringLiteral("edit.copyToOtherPane"),
                                                tr("Edit: Copy to Other Pane"), QKeySequence(Qt::CTRL | Qt::Key_F5));
    connect(copyToOther, &QAction::triggered, this, [this] { transferToOtherPane(/*move=*/false); });

    QAction *moveToOther = editMenu->addAction(tr("&Move to Other Pane"));
    ShortcutManager::instance().registerAction(moveToOther, QStringLiteral("edit.moveToOtherPane"),
                                                tr("Edit: Move to Other Pane"), QKeySequence(Qt::CTRL | Qt::Key_F6));
    connect(moveToOther, &QAction::triggered, this, [this] { transferToOtherPane(/*move=*/true); });
    editMenu->addSeparator();

    QAction *newTab = editMenu->addAction(tr("&New Tab"));
    ShortcutManager::instance().registerAction(newTab, QStringLiteral("tab.new"), tr("Tab: New"),
                                                QKeySequence(Qt::CTRL | Qt::Key_T));
    connect(newTab, &QAction::triggered, this, [this] {
        if (PaneContainer *container = containerOf(activePane()))
            container->addNewTab();
    });

    QAction *closeTab = editMenu->addAction(tr("C&lose Tab"));
    ShortcutManager::instance().registerAction(closeTab, QStringLiteral("tab.close"), tr("Tab: Close"),
                                                QKeySequence(Qt::CTRL | Qt::Key_W));
    connect(closeTab, &QAction::triggered, this, [this] {
        if (PaneContainer *container = containerOf(activePane()))
            container->closeCurrentTab();
    });

    QAction *duplicateTab = editMenu->addAction(tr("&Duplicate Tab"));
    ShortcutManager::instance().registerAction(duplicateTab, QStringLiteral("tab.duplicate"), tr("Tab: Duplicate"),
                                                QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T));
    connect(duplicateTab, &QAction::triggered, this, [this] {
        if (PaneContainer *container = containerOf(activePane()))
            container->duplicateTab(container->currentIndex());
    });

    QAction *nextPane = editMenu->addAction(tr("Switch to Other &Pane"));
    ShortcutManager::instance().registerAction(nextPane, QStringLiteral("pane.switchToOther"),
                                                tr("Pane: Switch to Other Pane"), QKeySequence(Qt::Key_F6));
    connect(nextPane, &QAction::triggered, this, [this] {
        if (FilePane *pane = otherPane())
            pane->focusView();
    });
}

void MainWindow::updateUndoAction()
{
    m_undoAction->setEnabled(UndoManager::instance().canUndo());
    m_undoAction->setText(UndoManager::instance().canUndo() ? UndoManager::instance().description() : tr("&Undo"));
}

FilePane *MainWindow::activePane() const
{
    if (m_lastFocusedPane)
        return m_lastFocusedPane;
    return m_grid->findChild<FilePane *>();
}

PaneContainer *MainWindow::containerOf(FilePane *pane) const
{
    for (QWidget *w = pane; w; w = w->parentWidget()) {
        if (auto *container = qobject_cast<PaneContainer *>(w))
            return container;
    }
    return nullptr;
}

// "The other pane" for the two-pane commands: the pane the user was in
// just before this one if it is in a different pane container and still on
// screen, otherwise the next container in the grid. Null with one pane.
FilePane *MainWindow::otherPane() const
{
    FilePane *active = activePane();
    PaneContainer *activeContainer = containerOf(active);
    if (m_secondLastFocusedPane && m_secondLastFocusedPane->isVisible()
        && containerOf(m_secondLastFocusedPane) != activeContainer) {
        return m_secondLastFocusedPane;
    }
    const QList<PaneContainer *> containers = m_grid->containers();
    const int index = containers.indexOf(activeContainer);
    if (containers.size() < 2 || index < 0)
        return nullptr;
    return containers.at((index + 1) % containers.size())->currentPane();
}

void MainWindow::transferToOtherPane(bool move)
{
    FilePane *source = activePane();
    FilePane *dest = otherPane();
    if (!source || !dest) {
        statusBar()->showMessage(tr("There is no other pane to send to: switch to a 2 or 4 pane layout first."), 5000);
        return;
    }
    source->transferSelectionTo(dest, move);
}

void MainWindow::refreshAllPanes()
{
    const QList<FilePane *> panes = m_grid->findChildren<FilePane *>();
    for (FilePane *pane : panes)
        pane->refresh();
}

// Hooks up the per-container signals. Containers come and go with the
// layout, so this runs again after every layout change.
void MainWindow::watchContainers()
{
    // A member-function slot, not a lambda: Qt::UniqueConnection (needed
    // because this runs again for containers that are already connected)
    // only works with those -- with a lambda Qt refuses the connection.
    const QList<PaneContainer *> containers = m_grid->containers();
    for (PaneContainer *container : containers) {
        connect(container, &PaneContainer::openInOtherPaneRequested, this, &MainWindow::openInOtherPane,
                Qt::UniqueConnection);
    }
}

void MainWindow::openInOtherPane(const QString &path)
{
    auto *container = qobject_cast<PaneContainer *>(sender());
    const QList<PaneContainer *> all = m_grid->containers();
    const int index = all.indexOf(container);
    if (all.size() < 2 || index < 0) {
        statusBar()->showMessage(tr("There is no other pane: switch to a 2 or 4 pane layout first."), 5000);
        return;
    }
    all.at((index + 1) % all.size())->openTab(path);
}

void MainWindow::performUndo()
{
    UndoManager &undo = UndoManager::instance();
    if (!undo.canUndo())
        return;

    const UndoManager::Record preview = undo.lastRecord();
    QString question;
    switch (preview.kind) {
    case UndoManager::Kind::Copy:
        question = tr("Move the %n copied item(s) to the Trash?", nullptr, preview.currentPaths.size());
        break;
    case UndoManager::Kind::Move:
        question = tr("Move %n item(s) back to where they came from?", nullptr, preview.currentPaths.size());
        break;
    case UndoManager::Kind::Rename:
        question = tr("Give %n item(s) their previous name back?", nullptr, preview.currentPaths.size());
        break;
    case UndoManager::Kind::None:
        return;
    }
    if (QMessageBox::question(this, undo.description(), question) != QMessageBox::Yes)
        return;

    const UndoManager::Record record = undo.take();
    QStringList problems;

    if (record.kind == UndoManager::Kind::Copy) {
        QStringList existing;
        for (const QString &path : record.currentPaths) {
            if (QFileInfo::exists(path))
                existing.append(path);
        }
        if (!existing.isEmpty()) {
            FileOpRequest request;
            request.kind = FileOpKind::Delete;
            request.sourcePaths = existing;
            if (FileOpHandle *handle = OpsEngine::instance().submit(request)) {
                new ProgressDialog(tr("Undoing Copy"), handle, this);
                connect(handle, &FileOpHandle::finished, this, [this](bool, const QStringList &) { refreshAllPanes(); });
            }
        }
        return;
    }

    // Move and Rename both come down to "put each item back at its
    // original path". Done one by one with a plain rename where the name
    // changed (a rename, or a move that had to pick a new name); moves
    // that kept their name go through OpsEngine grouped by original
    // folder, which also works across volumes and shows progress.
    QHash<QString, QStringList> moveBackByFolder;
    for (int i = 0; i < record.currentPaths.size(); ++i) {
        const QString current = record.currentPaths.at(i);
        const QString original = record.originalPaths.at(i);
        const QString name = QFileInfo(current).fileName();
        if (!QFileInfo::exists(current)) {
            problems.append(tr("%1: no longer there").arg(name));
            continue;
        }
        if (QFileInfo::exists(original)) {
            problems.append(tr("%1: its original place is taken").arg(name));
            continue;
        }
        const bool sameName = name == QFileInfo(original).fileName();
        if (record.kind == UndoManager::Kind::Move && sameName) {
            moveBackByFolder[QFileInfo(original).absolutePath()].append(current);
        } else if (!QDir().rename(current, original)) {
            problems.append(tr("%1: could not be put back").arg(name));
        }
    }

    for (auto it = moveBackByFolder.constBegin(); it != moveBackByFolder.constEnd(); ++it) {
        FileOpRequest request;
        request.kind = FileOpKind::Move;
        request.sourcePaths = it.value();
        request.destDir = it.key();
        if (FileOpHandle *handle = OpsEngine::instance().submit(request)) {
            new ProgressDialog(tr("Undoing Move"), handle, this);
            connect(handle, &FileOpHandle::finished, this, [this](bool, const QStringList &) { refreshAllPanes(); });
        }
    }

    refreshAllPanes();
    if (!problems.isEmpty()) {
        QMessageBox::warning(this, tr("Undo"),
                             tr("Some items could not be put back:\n%1").arg(problems.join(QLatin1Char('\n'))));
    }
}

void MainWindow::openSessionManager()
{
    auto *dialog = new SessionManagerDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);

    connect(dialog, &SessionManagerDialog::saveRequested, this, [this](const QString &name) { saveSessionNamed(name); });
    connect(dialog, &SessionManagerDialog::loadRequested, this, [this](const QString &name) { loadSessionNamed(name); });

    dialog->exec();

    // Covers a deletion too (the dialog has no separate signal for that):
    // the recent list may have dropped an entry, and if the deleted
    // session was the active one, its name no longer refers to anything.
    if (!m_currentSessionName.isEmpty() && !SessionManager::exists(m_currentSessionName))
        setCurrentSessionName(QString());
    rebuildRecentSessionsMenu();
}

void MainWindow::loadSessionNamed(const QString &name)
{
    SessionData data;
    if (!SessionManager::load(name, data)) {
        QMessageBox::warning(this, tr("lvdExplorer"), tr("Could not load session “%1”.").arg(name));
        return;
    }
    applySession(data);
    SessionManager::noteSessionUsed(name);
    setCurrentSessionName(name);
    rebuildRecentSessionsMenu();
}

void MainWindow::saveSessionNamed(const QString &name)
{
    if (!SessionManager::save(name, captureSession())) {
        QMessageBox::warning(this, tr("lvdExplorer"), tr("Could not save session “%1”.").arg(name));
        return;
    }
    SessionManager::noteSessionUsed(name);
    setCurrentSessionName(name);
    rebuildRecentSessionsMenu();
}

void MainWindow::saveSession()
{
    if (m_currentSessionName.isEmpty()) {
        saveSessionAs();
        return;
    }
    saveSessionNamed(m_currentSessionName);
}

void MainWindow::saveSessionAs()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save Session"), tr("Session name:"), QLineEdit::Normal,
                                                 m_currentSessionName, &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    if (!SessionManager::isValidName(name.trimmed())) {
        QMessageBox::warning(this, tr("Save Session"),
                             tr("“%1” cannot be used as a session name: it must be a valid file name.")
                                 .arg(name.trimmed()));
        return;
    }
    saveSessionNamed(name.trimmed());
}

void MainWindow::setCurrentSessionName(const QString &name)
{
    m_currentSessionName = name;
    setWindowTitle(name.isEmpty() ? tr("lvdExplorer") : tr("%1 - lvdExplorer").arg(name));
}

void MainWindow::rebuildRecentSessionsMenu()
{
    const QList<QAction *> oldActions = m_recentSessionActions;
    for (QAction *action : oldActions)
        m_sessionMenu->removeAction(action);
    qDeleteAll(m_recentSessionActions);
    m_recentSessionActions.clear();

    for (const QString &name : SessionManager::recentSessionNames()) {
        auto *action = new QAction(name, m_sessionMenu);
        connect(action, &QAction::triggered, this, [this, name] { loadSessionNamed(name); });
        m_sessionMenu->insertAction(m_manageSessionsAction, action);
        m_recentSessionActions.append(action);
    }
}

SessionData MainWindow::captureSession() const
{
    SessionData data;
    data.window.geometry = saveGeometry();
    data.window.state = saveState();
    m_grid->captureInto(data);
    return data;
}

void MainWindow::applySession(const SessionData &data)
{
    if (!data.window.geometry.isEmpty())
        restoreGeometry(data.window.geometry);
    if (!data.window.state.isEmpty())
        restoreState(data.window.state);

    QStringList unavailable;
    m_grid->applyFrom(data, &unavailable);
    watchContainers();

    // One message for the whole session, not a dialog per tab: each tab
    // whose folder is gone has already opened its nearest existing parent.
    if (!unavailable.isEmpty()) {
        for (QString &path : unavailable)
            path = QDir::toNativeSeparators(path);
        statusBar()->showMessage(tr("%n saved folder(s) no longer exist and were opened at their nearest parent: %1",
                                    nullptr, unavailable.size())
                                     .arg(unavailable.join(QStringLiteral(", "))),
                                 15000);
    }
}
