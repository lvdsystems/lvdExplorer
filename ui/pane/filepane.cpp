#include "ui/pane/filepane.h"

#include "core/archive/archivecreatetask.h"
#include "core/archive/archiveextractalltask.h"
#include "core/archive/archiveextracttask.h"
#include "core/archive/archivereader.h"
#include "core/fsmodel/drivelisttask.h"
#include "core/fsmodel/filesystemmodel.h"
#include "core/ops/fileophandle.h"
#include "core/ops/fileoprequest.h"
#include "core/ops/fsutil.h"
#include "core/ops/opsengine.h"
#include "platform/platformshell.h"
#include "ui/bookmarks/bookmarkmanager.h"
#include "ui/clipboard/fileclipboard.h"
#include "ui/customactions/customactionmanager.h"
#include "ui/dialogs/batchrenamedialog.h"
#include "ui/dialogs/checksumdialog.h"
#include "ui/dialogs/progressdialog.h"
#include "ui/resources/iconfactory.h"
#include "ui/settings/viewsettings.h"
#include "ui/shortcuts/shortcutmanager.h"
#include "ui/undo/undomanager.h"
#include "ui/view/filetreeview.h"
#include "ui/widgets/breadcrumbbar.h"

#include <QAbstractItemDelegate>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QEventLoop>
#include <QRegularExpression>
#include <QTimer>
#include <QCheckBox>
#include <QComboBox>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QHash>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QProcess>
#include <QStorageInfo>
#include <QStyle>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QToolBar>
#include <QUuid>
#include <QToolButton>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

namespace {

// Entries opened or copied out of an archive are extracted here. The temp
// root is removed when the process exits.
QString archiveTempRoot()
{
    static QTemporaryDir root;
    return root.isValid() ? root.path() : QDir::tempPath();
}

QString newArchiveTempFolder()
{
    const QString folder = QDir(archiveTempRoot()).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QDir().mkpath(folder);
    return folder;
}

// "name.ext" -> "name (2).ext", skipping already-taken numbers. Shared by
// New Folder and every New File custom action.
QString uniqueDestinationName(const QDir &dir, const QString &desiredName)
{
    if (!QFileInfo::exists(dir.filePath(desiredName)))
        return desiredName;

    const QFileInfo info(desiredName);
    const QString suffix = info.suffix();
    const QString baseName = suffix.isEmpty() ? desiredName : info.completeBaseName();

    int n = 2;
    QString candidate;
    do {
        candidate = suffix.isEmpty() ? QStringLiteral("%1 (%2)").arg(baseName).arg(n)
                                      : QStringLiteral("%1 (%2).%3").arg(baseName).arg(n).arg(suffix);
        ++n;
    } while (QFileInfo::exists(dir.filePath(candidate)));
    return candidate;
}

} // namespace

FilePane::FilePane(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_StyledBackground, true);

    m_model = new FileSystemModel(this);

    m_view = new FileTreeView(this);
    m_view->setOwnerPane(this);
    m_view->setModel(m_model);
    m_view->setRootIsDecorated(false);
    m_view->setUniformRowHeights(true);
    m_view->setAlternatingRowColors(true);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSortingEnabled(true);
    m_view->sortByColumn(FileSystemModel::NameColumn, Qt::AscendingOrder);
    m_view->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    // Every column user-resizable (Stretch forbids manual resizing, and
    // QTreeView defaults to stretching the last section -- both disabled
    // so Name/Size/Type/Date modified all behave the same way).
    m_view->header()->setSectionResizeMode(QHeaderView::Interactive);
    m_view->header()->setStretchLastSection(false);
    m_view->header()->resizeSection(FileSystemModel::NameColumn, 240);
    m_view->header()->resizeSection(FileSystemModel::SizeColumn, 90);
    m_view->header()->resizeSection(FileSystemModel::TypeColumn, 110);
    m_view->header()->resizeSection(FileSystemModel::ModifiedColumn, 150);
    m_view->header()->resizeSection(FileSystemModel::AttributesColumn, 80);
    m_view->header()->setSectionHidden(FileSystemModel::AttributesColumn, true); // opt-in, via the header's menu
    m_view->header()->setMinimumSectionSize(40);
    m_view->header()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_view->header(), &QHeaderView::customContextMenuRequested, this, &FilePane::showHeaderMenu);
    // Whenever another column or the pane itself changes width, the Name
    // column takes up the difference (see fitNameColumn()).
    connect(m_view->header(), &QHeaderView::sectionResized, this, [this](int section) {
        if (section != FileSystemModel::NameColumn)
            fitNameColumn();
    });
    m_view->viewport()->installEventFilter(this);
    m_model->setShowHidden(ViewSettings::instance().showHidden());
    connect(&ViewSettings::instance(), &ViewSettings::changed, this, [this] {
        m_model->setShowHidden(ViewSettings::instance().showHidden());
        fitNameColumn();
    });
    m_view->setDragEnabled(true);
    m_view->setAcceptDrops(true);
    m_view->setDropIndicatorShown(true);
    m_view->setDragDropMode(QAbstractItemView::DragDrop);

    // Breadcrumb and filter share one row --
    // they were two separate full-width rows before, which was one row of
    // chrome more than this pane needed.
    m_breadcrumb = new BreadcrumbBar(this);

    auto *addressBar = new QWidget(this);
    auto *addressLayout = new QHBoxLayout(addressBar);
    addressLayout->setContentsMargins(4, 2, 4, 2);
    m_filterEdit = new QLineEdit(addressBar);
    m_filterEdit->setPlaceholderText(tr("Filter this folder…"));
    m_filterEdit->setClearButtonEnabled(true);
    m_filterEdit->setMaximumWidth(220);
    // Both may shrink well below their natural width: the pane's own
    // minimum (see minimumSizeHint()) must not depend on its content.
    m_filterEdit->setMinimumWidth(50);
    m_filterModeCombo = new QComboBox(addressBar);
    m_filterModeCombo->addItem(tr("Substring"));
    m_filterModeCombo->addItem(tr("Regex"));
    m_filterModeCombo->addItem(tr("Wildcard"));
    m_filterModeCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_filterModeCombo->setMinimumContentsLength(4);
    m_filterModeCombo->setToolTip(
        tr("How the filter text is matched: plain substring, regular expression, or \"*\"/\"?\" wildcards."));
    addressLayout->addWidget(m_breadcrumb, 1);
    addressLayout->addWidget(m_filterEdit);
    addressLayout->addWidget(m_filterModeCombo);

    auto *toolBar = new QToolBar(this);
    toolBar->setIconSize(QSize(16, 16));
    m_backAction = toolBar->addAction(style()->standardIcon(QStyle::SP_ArrowBack), tr("Back"));
    m_forwardAction = toolBar->addAction(style()->standardIcon(QStyle::SP_ArrowForward), tr("Forward"));
    m_upAction = toolBar->addAction(style()->standardIcon(QStyle::SP_ArrowUp), tr("Up"));
    m_refreshAction = toolBar->addAction(style()->standardIcon(QStyle::SP_BrowserReload), tr("Refresh"));

    // WidgetWithChildrenShortcut (rather than the default WindowShortcut)
    // scopes each of these to the pane that owns them: with 2+ panes open
    // in the same window, WindowShortcut would register the *same* Alt+Left
    // etc. on every pane's action simultaneously, and Qt treats that as an
    // ambiguous shortcut (fires on none of them). Associating the action
    // with both the toolbar and the view means it fires whichever of the
    // two currently has focus.
    for (QAction *navAction : {m_backAction, m_forwardAction, m_upAction, m_refreshAction}) {
        navAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        m_view->addAction(navAction);
    }

    ShortcutManager::instance().registerAction(m_backAction, QStringLiteral("pane.back"), tr("Pane: Back"),
                                                QKeySequence(Qt::ALT | Qt::Key_Left));
    ShortcutManager::instance().registerAction(m_forwardAction, QStringLiteral("pane.forward"), tr("Pane: Forward"),
                                                QKeySequence(Qt::ALT | Qt::Key_Right));
    ShortcutManager::instance().registerAction(m_upAction, QStringLiteral("pane.up"), tr("Pane: Up"),
                                                QKeySequence(Qt::ALT | Qt::Key_Up));
    ShortcutManager::instance().registerAction(m_refreshAction, QStringLiteral("pane.refresh"), tr("Pane: Refresh"),
                                                QKeySequence::Refresh);

    // Back/Forward double as history lists: the arrow next to each button
    // opens the folders it would step through, nearest first.
    for (QAction *historyAction : {m_backAction, m_forwardAction}) {
        auto *button = qobject_cast<QToolButton *>(toolBar->widgetForAction(historyAction));
        if (!button)
            continue;
        auto *historyMenu = new QMenu(button);
        button->setMenu(historyMenu);
        button->setPopupMode(QToolButton::MenuButtonPopup);
        const bool backwards = historyAction == m_backAction;
        connect(historyMenu, &QMenu::aboutToShow, this, [this, historyMenu, backwards] {
            historyMenu->clear();
            const int step = backwards ? -1 : 1;
            int shown = 0;
            for (int i = m_historyIndex + step; i >= 0 && i < m_history.size() && shown < 15; i += step, ++shown) {
                QAction *entry = historyMenu->addAction(QDir::toNativeSeparators(m_history.at(i)));
                connect(entry, &QAction::triggered, this, [this, i] {
                    if (i < 0 || i >= m_history.size())
                        return;
                    m_historyIndex = i;
                    navigateInternal(m_history.at(i));
                });
            }
        });
    }

    connect(m_backAction, &QAction::triggered, this, &FilePane::goBack);
    connect(m_forwardAction, &QAction::triggered, this, &FilePane::goForward);
    connect(m_upAction, &QAction::triggered, this, &FilePane::goUp);
    connect(m_refreshAction, &QAction::triggered, this, &FilePane::refresh);

    auto *backspaceUpAction = new QAction(tr("Up"), m_view);
    backspaceUpAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    ShortcutManager::instance().registerAction(backspaceUpAction, QStringLiteral("pane.upBackspace"),
                                                tr("Pane: Up (Backspace)"), QKeySequence(Qt::Key_Backspace));
    m_view->addAction(backspaceUpAction);
    connect(backspaceUpAction, &QAction::triggered, this, &FilePane::goUp);

    toolBar->addSeparator();
    auto *newFolderAction = toolBar->addAction(IconFactory::newFolder(), tr("New Folder"));
    newFolderAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_view->addAction(newFolderAction);
    ShortcutManager::instance().registerAction(newFolderAction, QStringLiteral("pane.newFolder"),
                                                tr("Pane: New Folder"),
                                                QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    connect(newFolderAction, &QAction::triggered, this, &FilePane::createNewFolder);

    // Minimal "volume list" quick-access: a real
    // favorites/drives sidebar tree isn't built yet, so this is a
    // deliberately small MVP rather than that fuller planned feature.
    auto *drivesButton = new QToolButton(toolBar);
    drivesButton->setIcon(IconFactory::drives());
    drivesButton->setText(tr("Drives"));
    drivesButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    drivesButton->setToolTip(tr("Jump to a drive or volume"));
    drivesButton->setPopupMode(QToolButton::InstantPopup);
    auto *drivesMenu = new QMenu(drivesButton);
    connect(drivesMenu, &QMenu::aboutToShow, this, [this, drivesMenu] {
        // Populated asynchronously via DriveListTask: QStorageInfo's own
        // isReady()/displayName() calls can block for a long network
        // timeout when a mapped drive points at a currently-unreachable
        // share, which used to freeze the whole app the moment this menu
        // was opened. Shows a placeholder immediately and fills in the
        // real list once the background scan reports back instead.
        drivesMenu->clear();
        QAction *loadingAction = drivesMenu->addAction(tr("Loading…"));
        loadingAction->setEnabled(false);

        auto *task = new DriveListTask;
        connect(task, &DriveListTask::finished, this, [this, drivesMenu](const QVector<DriveEntry> &drives) {
            drivesMenu->clear();
            if (drives.isEmpty()) {
                drivesMenu->addAction(tr("No drives found"))->setEnabled(false);
                return;
            }
            for (const DriveEntry &drive : drives) {
                QAction *action = drivesMenu->addAction(drive.label);
                connect(action, &QAction::triggered, this, [this, path = drive.rootPath] { navigateTo(path); });
            }
        });
        QThreadPool::globalInstance()->start(task);
    });
    drivesButton->setMenu(drivesMenu);
    toolBar->addWidget(drivesButton);

    toolBar->addSeparator();
    m_readOnlyCheck = new QCheckBox(tr("Read-only"), toolBar);
    m_readOnlyCheck->setToolTip(
        tr("Blocks delete, rename, and move operations in this pane (§10). Copying into it is still allowed."));
    connect(m_readOnlyCheck, &QCheckBox::toggled, this, &FilePane::setReadOnly);
    toolBar->addWidget(m_readOnlyCheck);

    m_calculateFolderSizesCheck = new QCheckBox(tr("Folder sizes"), toolBar);
    m_calculateFolderSizesCheck->setToolTip(
        tr("Computes each folder's total size in the background and makes the Size column sortable for folders "
           "too. Off by default since walking every subfolder is real disk I/O a plain listing doesn't need."));
    connect(m_calculateFolderSizesCheck, &QCheckBox::toggled, this, &FilePane::setCalculateFolderSizes);
    toolBar->addWidget(m_calculateFolderSizesCheck);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(toolBar);
    layout->addWidget(addressBar);
    layout->addWidget(m_view, 1);

    connect(m_filterEdit, &QLineEdit::textChanged, m_model, &FileSystemModel::setFilterText);
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this] {
        updateFilterFeedback();
        updateStatusText();
    });
    connect(m_filterModeCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        const auto mode = index == 1   ? FileSystemModel::FilterMode::Regex
                         : index == 2  ? FileSystemModel::FilterMode::Wildcard
                                       : FileSystemModel::FilterMode::Substring;
        m_model->setFilterMode(mode);
        updateFilterFeedback();
    });

    auto *focusFilterAction = new QAction(tr("Filter"), this);
    focusFilterAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(focusFilterAction);
    ShortcutManager::instance().registerAction(focusFilterAction, QStringLiteral("pane.focusFilter"),
                                                tr("Pane: Focus Filter"),
                                                QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    connect(focusFilterAction, &QAction::triggered, this, [this] {
        m_filterEdit->setFocus();
        m_filterEdit->selectAll();
    });

    auto *editAddressAction = new QAction(tr("Edit Address"), this);
    editAddressAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(editAddressAction);
    ShortcutManager::instance().registerAction(editAddressAction, QStringLiteral("pane.editAddress"),
                                                tr("Pane: Edit Address"), QKeySequence(Qt::CTRL | Qt::Key_L));
    connect(editAddressAction, &QAction::triggered, this, [this] { m_breadcrumb->beginEditing(); });

    auto *copyPathAction = new QAction(tr("Copy Path"), m_view);
    copyPathAction->setShortcutContext(Qt::WidgetShortcut);
    m_view->addAction(copyPathAction);
    ShortcutManager::instance().registerAction(copyPathAction, QStringLiteral("pane.copyPath"), tr("Pane: Copy Path"),
                                                QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    connect(copyPathAction, &QAction::triggered, this, &FilePane::copySelectedPaths);

    auto *selectPatternAction = new QAction(tr("Select by Pattern..."), m_view);
    selectPatternAction->setShortcutContext(Qt::WidgetShortcut);
    m_view->addAction(selectPatternAction);
    ShortcutManager::instance().registerAction(selectPatternAction, QStringLiteral("pane.selectPattern"),
                                                tr("Pane: Select by Pattern"), QKeySequence(Qt::CTRL | Qt::Key_Plus));
    connect(selectPatternAction, &QAction::triggered, this, &FilePane::selectByPattern);

    // An inline rename is undoable like any other rename.
    connect(m_model, &FileSystemModel::entryRenamed, this, [](const QString &oldPath, const QString &newPath) {
        UndoManager::instance().record(UndoManager::Kind::Rename, {oldPath}, {newPath});
    });

    connect(m_view, &FileTreeView::activated, this, &FilePane::onActivated);
    connect(m_view, &FileTreeView::customContextMenuRequested, this, &FilePane::showContextMenu);
    connect(m_breadcrumb, &BreadcrumbBar::pathActivated, this, &FilePane::onBreadcrumbPathActivated);
    connect(m_model, &FileSystemModel::errorOccurred, this, [this](const QString &message) {
        QMessageBox::warning(this, tr("lvdExplorer"), message);
    });

    connect(m_view, &FileTreeView::editStarted, this, [this] { m_model->setAutoRefreshSuspended(true); });
    connect(m_view->itemDelegate(), &QAbstractItemDelegate::closeEditor, this, &FilePane::onEditorClosed);
    connect(m_model, &FileSystemModel::scanAboutToStart, this, &FilePane::rememberSelection);
    connect(m_model, &FileSystemModel::scanFinished, this, &FilePane::restoreSelection);

    auto *deleteAction = new QAction(tr("Delete"), m_view);
    deleteAction->setShortcutContext(Qt::WidgetShortcut);
    ShortcutManager::instance().registerAction(deleteAction, QStringLiteral("pane.delete"), tr("Pane: Delete"),
                                                QKeySequence::Delete);
    connect(deleteAction, &QAction::triggered, this, &FilePane::deleteSelected);
    m_view->addAction(deleteAction);

    auto *deletePermanentlyAction = new QAction(tr("Delete Permanently"), m_view);
    deletePermanentlyAction->setShortcutContext(Qt::WidgetShortcut);
    ShortcutManager::instance().registerAction(deletePermanentlyAction, QStringLiteral("pane.deletePermanently"),
                                                tr("Pane: Delete Permanently"),
                                                QKeySequence(Qt::SHIFT | Qt::Key_Delete));
    connect(deletePermanentlyAction, &QAction::triggered, this, [this] { deleteSelection(/*permanently=*/true); });
    m_view->addAction(deletePermanentlyAction);

    auto *renameAction = new QAction(tr("Rename"), m_view);
    renameAction->setShortcutContext(Qt::WidgetShortcut);
    ShortcutManager::instance().registerAction(renameAction, QStringLiteral("pane.rename"), tr("Pane: Rename"),
                                                QKeySequence(Qt::Key_F2));
    connect(renameAction, &QAction::triggered, this, &FilePane::renameSelected);
    m_view->addAction(renameAction);

    // Cut/Copy don't need a read-only check here: they only stage the
    // system clipboard. The eventual Move (a Cut's paste) is what
    // OpsEngine::submit() actually blocks at paste time if the source was
    // read-only (§10) -- which also correctly covers pasting somewhere
    // else entirely, including another window.
    m_cutAction = new QAction(tr("Cut"), m_view);
    m_cutAction->setShortcutContext(Qt::WidgetShortcut);
    ShortcutManager::instance().registerAction(m_cutAction, QStringLiteral("pane.cut"), tr("Pane: Cut"),
                                                QKeySequence::Cut);
    connect(m_cutAction, &QAction::triggered, this, &FilePane::cutSelected);
    m_view->addAction(m_cutAction);

    m_copyAction = new QAction(tr("Copy"), m_view);
    m_copyAction->setShortcutContext(Qt::WidgetShortcut);
    ShortcutManager::instance().registerAction(m_copyAction, QStringLiteral("pane.copy"), tr("Pane: Copy"),
                                                QKeySequence::Copy);
    connect(m_copyAction, &QAction::triggered, this, &FilePane::copySelected);
    m_view->addAction(m_copyAction);

    m_pasteAction = new QAction(tr("Paste"), m_view);
    m_pasteAction->setShortcutContext(Qt::WidgetShortcut);
    ShortcutManager::instance().registerAction(m_pasteAction, QStringLiteral("pane.paste"), tr("Pane: Paste"),
                                                QKeySequence::Paste);
    connect(m_pasteAction, &QAction::triggered, this, &FilePane::pasteClipboard);
    m_view->addAction(m_pasteAction);

    connect(m_model, &FileSystemModel::scanFinished, this, [this](int, int) { updateStatusText(); });
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        updateStatusText();
        emit currentItemChanged(currentItemPath());
    });
    connect(m_view->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this] { emit currentItemChanged(currentItemPath()); });
    updateFrame();
    updateStatusText();
}

QString FilePane::currentItemPath() const
{
    const QItemSelectionModel *selection = m_view->selectionModel();
    const QModelIndex current = selection->currentIndex();
    if (current.isValid() && selection->isRowSelected(current.row(), current.parent()))
        return pathForIndex(current);
    const QList<QModelIndex> selected = selectedNameIndexes();
    return selected.isEmpty() ? QString() : pathForIndex(selected.first());
}

QSize FilePane::minimumSizeHint() const
{
    // Fixed and small on purpose. Left to the layout, a pane's minimum
    // followed its content (toolbar, address row), and through the
    // splitters that became the window's minimum: with deep folders open
    // the window could not be made smaller, and dividers would not move.
    return QSize(220, 160);
}

bool FilePane::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_view->viewport() && event->type() == QEvent::Resize)
        fitNameColumn();
    return QWidget::eventFilter(watched, event);
}

// Gives the Name column whatever width the visible other columns leave,
// so the list fills the pane exactly: no horizontal scrollbar in a narrow
// pane, no dead space in a wide one. The other columns stay freely
// resizable; resizing one of them re-fits Name.
void FilePane::fitNameColumn()
{
    if (m_fittingNameColumn || !ViewSettings::instance().fitNameColumn())
        return;
    QHeaderView *header = m_view->header();
    if (header->isSectionHidden(FileSystemModel::NameColumn))
        return;

    int others = 0;
    for (int section = 0; section < header->count(); ++section) {
        if (section != FileSystemModel::NameColumn && !header->isSectionHidden(section))
            others += header->sectionSize(section);
    }
    const int width = qMax(120, m_view->viewport()->width() - others);
    if (width == header->sectionSize(FileSystemModel::NameColumn))
        return;
    m_fittingNameColumn = true;
    header->resizeSection(FileSystemModel::NameColumn, width);
    m_fittingNameColumn = false;
}

void FilePane::showHeaderMenu(const QPoint &pos)
{
    QHeaderView *header = m_view->header();
    QMenu menu(this);
    for (int section = FileSystemModel::SizeColumn; section < FileSystemModel::ColumnCount; ++section) {
        QAction *action = menu.addAction(m_model->headerData(section, Qt::Horizontal, Qt::DisplayRole).toString());
        action->setCheckable(true);
        action->setChecked(!header->isSectionHidden(section));
        connect(action, &QAction::toggled, this, [this, header, section](bool visible) {
            header->setSectionHidden(section, !visible);
            fitNameColumn();
        });
    }
    menu.exec(header->mapToGlobal(pos));
}

void FilePane::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    updateFrame();
}

// One frame, three states: read-only (orange) wins over active (the
// palette's highlight colour); an inactive pane keeps a border of the same
// width in the window colour, so nothing shifts when focus moves.
void FilePane::updateFrame()
{
    QString color = QStringLiteral("palette(window)");
    if (m_readOnly)
        color = QStringLiteral("#d9822b");
    else if (m_active)
        color = QStringLiteral("palette(highlight)");
    setStyleSheet(QStringLiteral("FilePane { border: 2px solid %1; }").arg(color));
}

void FilePane::updateFilterFeedback()
{
    const QString error = m_model->filterError();
    m_filterEdit->setStyleSheet(error.isEmpty() ? QString() : QStringLiteral("QLineEdit { color: #c62828; }"));
    m_filterEdit->setToolTip(error.isEmpty() ? QString() : tr("Not a valid regular expression: %1").arg(error));
}

void FilePane::focusView()
{
    m_view->setFocus();
}

void FilePane::copySelectedPaths()
{
    QStringList paths = selectedPaths();
    if (paths.isEmpty())
        paths.append(m_currentPath);
    for (QString &path : paths)
        path = QDir::toNativeSeparators(path);
    QApplication::clipboard()->setText(paths.join(QLatin1Char('\n')));
    showNotice(paths.size() == 1 ? tr("Path copied.") : tr("%1 paths copied.").arg(paths.size()));
}

void FilePane::selectByPattern()
{
    bool ok = false;
    const QString pattern = QInputDialog::getText(this, tr("Select by Pattern"),
                                                    tr("Select items whose name matches (wildcards * and ?):"),
                                                    QLineEdit::Normal, m_lastSelectPattern, &ok).trimmed();
    if (!ok || pattern.isEmpty())
        return;
    m_lastSelectPattern = pattern;

    const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(pattern),
                                QRegularExpression::CaseInsensitiveOption);
    QItemSelection selection;
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const QModelIndex nameIndex = m_model->index(row, FileSystemModel::NameColumn);
        if (re.match(nameIndex.data().toString()).hasMatch())
            selection.select(nameIndex, nameIndex);
    }
    m_view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    m_view->setFocus();
}

bool FilePane::restoreLocation(const QString &path)
{
    const QString cleaned = QDir::cleanPath(path);
    QString target = cleaned;
    // Walk up to the nearest folder that still exists: a session saved
    // with a since-removed folder, an unplugged drive, an offline share.
    while (!target.isEmpty() && !QFileInfo::exists(target) && !ArchiveReader::splitArchivePath(target, nullptr, nullptr)) {
        const QString parent = QFileInfo(target).absolutePath();
        if (parent == target)
            break;
        target = parent;
    }
    if (target.isEmpty() || !QFileInfo::exists(target))
        target = QDir::homePath();

    if (target != m_currentPath) {
        navigateInternal(target);
        pushHistory(target);
    }
    return FsUtil::sameFileName(target, cleaned);
}

void FilePane::navigateTo(const QString &path)
{
    const QString cleaned = QDir::cleanPath(path);
    const bool reachable = QFileInfo::exists(cleaned) || ArchiveReader::splitArchivePath(cleaned, nullptr, nullptr);
    if (cleaned.isEmpty() || !reachable) {
        QMessageBox::warning(this, tr("lvdExplorer"), tr("“%1” does not exist.").arg(path));
        return;
    }

    if (cleaned == m_currentPath)
        return;

    navigateInternal(cleaned);
    pushHistory(cleaned);
}

void FilePane::navigateInternal(const QString &path)
{
    // A filter typed for one folder makes the next one look empty; it only
    // carries over when asked to.
    if (path != m_currentPath && !ViewSettings::instance().keepFilterOnNavigate() && !m_filterEdit->text().isEmpty())
        m_filterEdit->clear();
    m_currentPath = path;
    m_inArchive = ArchiveReader::splitArchivePath(path, nullptr, nullptr);
    m_model->setReadOnly(changesBlocked());
    m_model->setRootPath(path);
    m_breadcrumb->setPath(path);
    updateNavigationActions();
    m_freeSpaceText.clear();
    updateFreeSpace();
    emit pathChanged(path);
}

void FilePane::pushHistory(const QString &path)
{
    if (m_historyIndex >= 0 && m_historyIndex < m_history.size() - 1)
        m_history.erase(m_history.begin() + m_historyIndex + 1, m_history.end());

    if (m_history.isEmpty() || m_history.last() != path)
        m_history.append(path);

    m_historyIndex = m_history.size() - 1;
    updateNavigationActions();
}

void FilePane::goBack()
{
    if (m_historyIndex <= 0)
        return;
    --m_historyIndex;
    navigateInternal(m_history.at(m_historyIndex));
}

void FilePane::goForward()
{
    if (m_historyIndex < 0 || m_historyIndex >= m_history.size() - 1)
        return;
    ++m_historyIndex;
    navigateInternal(m_history.at(m_historyIndex));
}

void FilePane::goUp()
{
    if (m_inArchive) {
        QString archive;
        QString inner;
        ArchiveReader::splitArchivePath(m_currentPath, &archive, &inner);
        if (inner.isEmpty()) {
            navigateToAndSelect(QFileInfo(archive).absolutePath(), archive);
            return;
        }
        const int slash = inner.lastIndexOf(QLatin1Char('/'));
        navigateTo(slash < 0 ? archive : archive + QLatin1Char('/') + inner.left(slash));
        return;
    }

    QDir dir(m_currentPath);
    if (!dir.cdUp())
        return;
    navigateTo(dir.absolutePath());
}

void FilePane::refresh()
{
    m_model->refresh();
}

void FilePane::updateNavigationActions()
{
    m_backAction->setEnabled(m_historyIndex > 0);
    m_forwardAction->setEnabled(m_historyIndex >= 0 && m_historyIndex < m_history.size() - 1);

    QDir dir(m_currentPath);
    m_upAction->setEnabled(m_inArchive || dir.cdUp());
}

void FilePane::onActivated(const QModelIndex &index)
{
    const QString path = m_model->filePath(index);
    if (path.isEmpty())
        return;

    if (m_model->isDir(index))
        navigateTo(path);
    else if (m_inArchive)
        openArchiveEntry(path);
    else if (ArchiveReader::isArchiveFile(path))
        navigateTo(path);
    else
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void FilePane::onBreadcrumbPathActivated(const QString &path)
{
    navigateTo(path);
}

QList<QModelIndex> FilePane::selectedNameIndexes() const
{
    return m_view->selectionModel()->selectedRows(FileSystemModel::NameColumn);
}

QStringList FilePane::selectedPaths() const
{
    QStringList paths;
    const auto indexes = selectedNameIndexes();
    paths.reserve(indexes.size());
    for (const QModelIndex &index : indexes)
        paths.append(m_model->filePath(index));
    return paths;
}

bool FilePane::isDirIndex(const QModelIndex &index) const
{
    return m_model->isDir(index);
}

QString FilePane::pathForIndex(const QModelIndex &index) const
{
    return m_model->filePath(index);
}

void FilePane::showContextMenu(const QPoint &pos)
{
    const auto indexes = selectedNameIndexes();
    const bool customActionsEnabled = CustomActionManager::instance().isEnabled() && !m_inArchive;

    QMenu menu(this);

    QHash<QAction *, CustomAction> customNewFileActions;
    const QList<CustomAction> newFileActions =
        customActionsEnabled ? CustomActionManager::instance().newFileActions() : QList<CustomAction>();

    QAction *newFolderAction = nullptr;
    if (newFileActions.isEmpty()) {
        newFolderAction = menu.addAction(IconFactory::newFolder(), tr("New Folder"));
        newFolderAction->setEnabled(!m_inArchive);
    } else {
        // At least one "New File" custom action is defined: fold "New
        // Folder" into a "New" submenu alongside them, same shape as
        // Explorer's New menu.
        QMenu *newMenu = menu.addMenu(IconFactory::newFolder(), tr("New"));
        newFolderAction = newMenu->addAction(tr("Folder"));
        for (const CustomAction &action : newFileActions)
            customNewFileActions.insert(newMenu->addAction(action.name), action);
    }
    menu.addSeparator();
    QAction *openAction = menu.addAction(tr("Open"));
    openAction->setEnabled(!indexes.isEmpty());

    QHash<QAction *, CustomAction> customOpenWithActions;
    if (customActionsEnabled && indexes.size() == 1) {
        const QList<CustomAction> matches = CustomActionManager::instance().openWithActionsFor(m_model->filePath(indexes.first()));
        if (!matches.isEmpty()) {
            QMenu *openWithMenu = menu.addMenu(tr("Open With"));
            for (const CustomAction &action : matches)
                customOpenWithActions.insert(openWithMenu->addAction(action.name), action);
        }
    }

    // Only when every selected item is an archive file sitting in a real
    // folder -- not inside one already (ArchiveReader needs an actual
    // openable file on disk, which a virtual in-archive path isn't).
    bool allSelectedAreArchives = !indexes.isEmpty() && !m_inArchive;
    for (const QModelIndex &idx : indexes) {
        if (isDirIndex(idx) || !ArchiveReader::isArchiveFile(m_model->filePath(idx))) {
            allSelectedAreArchives = false;
            break;
        }
    }
    QAction *extractHereAction = nullptr;
    QAction *extractToFolderAction = nullptr;
    if (allSelectedAreArchives) {
        extractHereAction = menu.addAction(tr("Extract Here"));
        extractToFolderAction = menu.addAction(
            indexes.size() == 1
                ? tr("Extract to \"%1\"").arg(QFileInfo(m_model->filePath(indexes.first())).completeBaseName())
                : tr("Extract to Folders"));
    }

    QAction *createZipAction = nullptr;
    if (!indexes.isEmpty() && !m_inArchive)
        createZipAction = menu.addAction(tr("Create Zip..."));
    // A read-only pane takes no new or replaced content from these: both
    // write into the folder being shown.
    if (m_readOnly) {
        for (QAction *action : {extractHereAction, extractToFolderAction, createZipAction}) {
            if (action)
                action->setEnabled(false);
        }
    }

    const bool singleFolderSelected = indexes.size() == 1 && isDirIndex(indexes.first());
    QAction *bookmarkAction = menu.addAction(
        IconFactory::bookmark(),
        singleFolderSelected
            ? tr("Add “%1” to Bookmarks").arg(QFileInfo(m_model->filePath(indexes.first())).fileName())
            : tr("Add This Folder to Bookmarks"));
    menu.addSeparator();
    QAction *renameAction = menu.addAction(tr("Rename"));
    renameAction->setEnabled(indexes.size() == 1);
    QAction *batchRenameAction = menu.addAction(IconFactory::batchRename(), tr("Batch Rename..."));
    batchRenameAction->setEnabled(indexes.size() >= 2);
    menu.addSeparator();
    QAction *cutAction = menu.addAction(tr("Cut"));
    cutAction->setEnabled(!indexes.isEmpty() && !m_inArchive);
    QAction *copyAction = menu.addAction(tr("Copy"));
    copyAction->setEnabled(!indexes.isEmpty());
    QAction *pasteAction = menu.addAction(tr("Paste"));
    pasteAction->setEnabled(!FileClipboard::get().isEmpty() && !m_inArchive);
    menu.addSeparator();
    QAction *copyPathAction = menu.addAction(tr("Copy Path"));
    QAction *selectPatternAction = menu.addAction(tr("Select by Pattern..."));
    menu.addSeparator();
    QAction *checksumAction = menu.addAction(IconFactory::checksum(), tr("Checksums..."));
    checksumAction->setEnabled(!indexes.isEmpty() && !m_inArchive);
    menu.addSeparator();
    QAction *terminalAction = menu.addAction(IconFactory::terminal(), tr("Open Terminal Here"));
    terminalAction->setEnabled(!m_inArchive);
    // Enabled with no selection too: an empty-space right-click shows the
    // folder's own background menu (Explorer's New/Paste/view options),
    // same as right-clicking empty space in Explorer itself.
    QAction *nativeMenuAction = menu.addAction(IconFactory::shellMenu(), tr("More Options (Shell Menu)..."));
    // The shell's own menu has Delete, Cut, Rename... that this app can't
    // intercept, so a read-only pane doesn't offer it at all.
    nativeMenuAction->setEnabled(!changesBlocked());
    menu.addSeparator();
    QAction *propertiesAction = menu.addAction(IconFactory::properties(), tr("Properties"));
    propertiesAction->setEnabled(!m_inArchive);
    menu.addSeparator();
    QAction *deleteAction = menu.addAction(tr("Delete"));
    deleteAction->setEnabled(!indexes.isEmpty());
    QAction *deletePermanentlyAction = menu.addAction(tr("Delete Permanently..."));
    deletePermanentlyAction->setEnabled(!indexes.isEmpty() && !m_inArchive);

    const QPoint globalPos = m_view->viewport()->mapToGlobal(pos);
    QAction *chosen = menu.exec(globalPos);
    if (chosen == newFolderAction)
        createNewFolder();
    else if (customNewFileActions.contains(chosen))
        createNewFile(customNewFileActions.value(chosen).newFileName);
    else if (customOpenWithActions.contains(chosen))
        launchOpenWith(customOpenWithActions.value(chosen), m_model->filePath(indexes.first()));
    else if (chosen == openAction && !indexes.isEmpty())
        onActivated(indexes.first());
    else if (chosen && chosen == extractHereAction)
        extractArchivesHere(selectedPaths());
    else if (chosen && chosen == extractToFolderAction)
        extractArchivesToSubfolder(selectedPaths());
    else if (chosen && chosen == createZipAction)
        createZipArchive(selectedPaths());
    else if (chosen == bookmarkAction)
        BookmarkManager::instance().add(singleFolderSelected ? pathForIndex(indexes.first()) : m_currentPath);
    else if (chosen == renameAction)
        renameSelected();
    else if (chosen == batchRenameAction)
        batchRenameSelected();
    else if (chosen == cutAction)
        cutSelected();
    else if (chosen == copyAction)
        copySelected();
    else if (chosen == pasteAction)
        pasteClipboard();
    else if (chosen == copyPathAction)
        copySelectedPaths();
    else if (chosen == selectPatternAction)
        selectByPattern();
    else if (chosen == deletePermanentlyAction)
        deleteSelection(/*permanently=*/true);
    else if (chosen == checksumAction)
        showChecksums();
    else if (chosen == terminalAction)
        PlatformShell::instance().openTerminalHere(m_currentPath);
    else if (chosen == nativeMenuAction)
        PlatformShell::instance().showNativeContextMenu(selectedPaths(), m_currentPath, globalPos, this);
    else if (chosen == propertiesAction)
        PlatformShell::instance().showProperties(indexes.isEmpty() ? QStringList{m_currentPath} : selectedPaths(), this);
    else if (chosen == deleteAction)
        deleteSelected();
}

void FilePane::selectAndOfferRenameAfterScan(const QString &path)
{
    // Select and immediately offer rename, matching Explorer/Nautilus
    // convention -- the auto-numbered name is just a placeholder. The scan
    // that refresh() kicks off is async, so the selection has to wait for
    // it to actually populate the row; SingleShotConnection means this
    // doesn't accumulate across repeated clicks. Skips the rename step in a
    // read-only pane -- renameSelected() would just reject it right back,
    // which would read as a confusing "error" immediately after a
    // successful creation.
    connect(m_model, &FileSystemModel::scanFinished, this,
            [this, path](int, int) {
                selectPath(path);
                if (!m_readOnly)
                    renameSelected();
            },
            Qt::SingleShotConnection);
}

void FilePane::createNewFolder()
{
    // Creating new content in a locked pane is deliberately not blocked
    // (§10): read-only guards delete/rename/move, not "add a thing that
    // wasn't there before". An archive can't take a new entry in place, though.
    if (m_inArchive) {
        showReadOnlyNotice(tr("Pane is read-only: new folder is blocked."));
        return;
    }

    QDir dir(m_currentPath);
    const QString candidateName = uniqueDestinationName(dir, tr("New Folder"));
    if (!dir.mkdir(candidateName)) {
        QMessageBox::warning(this, tr("New Folder"), tr("Could not create the new folder."));
        return;
    }

    selectAndOfferRenameAfterScan(dir.filePath(candidateName));
    refresh();
}

void FilePane::createNewFile(const QString &defaultName)
{
    if (m_inArchive) {
        showReadOnlyNotice(tr("Pane is read-only: new file is blocked."));
        return;
    }

    QDir dir(m_currentPath);
    const QString candidateName = uniqueDestinationName(dir, defaultName);
    QFile file(dir.filePath(candidateName));
    if (!file.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, tr("New File"), tr("Could not create the new file."));
        return;
    }
    file.close();

    selectAndOfferRenameAfterScan(dir.filePath(candidateName));
    refresh();
}

void FilePane::launchOpenWith(const CustomAction &action, const QString &filePath)
{
    QStringList args;
    const QString trimmedArguments = action.arguments.trimmed();
    if (trimmedArguments.isEmpty()) {
        args << filePath;
    } else {
        // "%1" is the one placeholder this supports; a command with its own
        // quoting needs can just omit it and rely on the plain-path
        // fallback above instead (Arguments left empty).
        QString expanded = trimmedArguments;
        expanded.replace(QStringLiteral("%1"), filePath);
        args = QProcess::splitCommand(expanded);
    }

    if (!QProcess::startDetached(action.programPath, args))
        QMessageBox::warning(this, tr("lvdExplorer"), tr("Could not launch “%1”.").arg(action.programPath));
}

FileOpHandle *FilePane::trackBackgroundJob(const QString &title)
{
    // Not an OpsEngine job, so nothing deletes this handle for us: it is
    // owned by the pane and released by whoever reports the job finished.
    auto *handle = new FileOpHandle(this);
    new ProgressDialog(title, handle, this);
    // Listed in the Operations panel next to the queued copy/move jobs.
    OpsEngine::instance().announce(handle, tr("%1 — %2").arg(title, QDir::toNativeSeparators(m_currentPath)));
    return handle;
}

void FilePane::startExtraction(const QString &archivePath, const QString &destDir, bool askOnConflict)
{
    FileOpHandle *handle = trackBackgroundJob(tr("Extracting"));
    auto *task = new ArchiveExtractAllTask(archivePath, destDir, handle->cancelFlag(), askOnConflict);
    connect(task, &ArchiveExtractAllTask::progress, handle, &FileOpHandle::progress);
    connect(task, &ArchiveExtractAllTask::byteProgress, handle, &FileOpHandle::byteProgress);
    connect(task, &ArchiveExtractAllTask::finished, this,
            [this, handle, archivePath](const QStringList &extracted, const QString &error) {
                const bool cancelled = error.isEmpty() && extracted.isEmpty() && handle->isCancelled();
                emit handle->finished(
                    cancelled,
                    error.isEmpty() ? QStringList() : QStringList{QFileInfo(archivePath).fileName() + QStringLiteral(": ") + error});
                handle->deleteLater();
                refresh();
            });
    QThreadPool::globalInstance()->start(task);
}

void FilePane::extractArchivesHere(const QStringList &archivePaths)
{
    if (changesBlocked()) {
        showReadOnlyNotice(tr("Pane is read-only: extracting here is blocked."));
        return;
    }
    for (const QString &archivePath : archivePaths)
        startExtraction(archivePath, m_currentPath, /*askOnConflict=*/true);
}

void FilePane::extractArchivesToSubfolder(const QStringList &archivePaths)
{
    if (changesBlocked()) {
        showReadOnlyNotice(tr("Pane is read-only: extracting here is blocked."));
        return;
    }
    const QDir dir(m_currentPath);
    for (const QString &archivePath : archivePaths) {
        QString baseName = QFileInfo(archivePath).completeBaseName();
        if (baseName.endsWith(QStringLiteral(".tar"), Qt::CaseInsensitive))
            baseName.chop(4); // "name.tar.gz" -> "name"
        const QString destDir = dir.filePath(uniqueDestinationName(dir, baseName));
        // Reserves the name synchronously: extraction itself happens on a
        // background task, so without this, two same-named archives
        // selected together would both compute the same "not taken yet"
        // folder name and race to extract into it.
        QDir().mkpath(destDir);
        startExtraction(archivePath, destDir, /*askOnConflict=*/false);
    }
}

void FilePane::createZipArchive(const QStringList &sourcePaths)
{
    if (sourcePaths.isEmpty())
        return;
    if (changesBlocked()) {
        showReadOnlyNotice(tr("Pane is read-only: creating a zip is blocked."));
        return;
    }

    // Single item selected: propose its own name. Several items selected:
    // there's no one source name to propose, so fall back to the folder
    // they're all sitting in (or a generic name at a drive root, where
    // that folder has no name of its own).
    QString proposedBaseName;
    if (sourcePaths.size() == 1) {
        proposedBaseName = QFileInfo(sourcePaths.first()).fileName();
    } else {
        proposedBaseName = QFileInfo(m_currentPath).fileName();
        if (proposedBaseName.isEmpty())
            proposedBaseName = tr("Archive");
    }

    const QDir dir(m_currentPath);
    QString zipPath;
    ArchiveFormat format = ArchiveFormat::Zip;
    bool addToExisting = false;
    while (true) {
        bool ok = false;
        QString name = QInputDialog::getText(this, tr("Create Zip"), tr("Archive file name (.zip or .7z):"),
                                              QLineEdit::Normal, proposedBaseName + QStringLiteral(".zip"), &ok);
        if (!ok)
            return;
        name = name.trimmed();
        if (name.isEmpty())
            return;
        if (name.endsWith(QStringLiteral(".7z"), Qt::CaseInsensitive)) {
            format = ArchiveFormat::SevenZip;
        } else {
            format = ArchiveFormat::Zip;
            if (!name.endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive))
                name += QStringLiteral(".zip");
        }
        if (!FsUtil::isValidFileName(name)) {
            QMessageBox::warning(this, tr("Create Zip"), tr("“%1” is not a valid name.").arg(name));
            continue;
        }

        zipPath = dir.filePath(name);
        if (QFileInfo::exists(zipPath)) {
            QMessageBox box(QMessageBox::Question, tr("Create Zip"), tr("“%1” already exists.").arg(name),
                            QMessageBox::NoButton, this);
            box.setInformativeText(tr("Add the selected items to it, or replace it with a new archive?"));
            QPushButton *addButton = box.addButton(tr("Add to It"), QMessageBox::AcceptRole);
            QPushButton *replaceButton = box.addButton(tr("Replace It"), QMessageBox::DestructiveRole);
            QPushButton *renameButton = box.addButton(tr("Choose Another Name"), QMessageBox::ActionRole);
            box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(addButton);
            box.exec();
            if (box.clickedButton() == renameButton)
                continue; // back to the name prompt, proposed name unchanged
            if (box.clickedButton() == addButton)
                addToExisting = true;
            else if (box.clickedButton() != replaceButton)
                return;
        }
        break;
    }

    FileOpHandle *handle = trackBackgroundJob(tr("Compressing"));
    auto *task = new ArchiveCreateTask(zipPath, sourcePaths, handle->cancelFlag(), format, addToExisting);
    connect(task, &ArchiveCreateTask::progress, handle, &FileOpHandle::progress);
    connect(task, &ArchiveCreateTask::byteProgress, handle, &FileOpHandle::byteProgress);
    connect(task, &ArchiveCreateTask::finished, this, [this, handle, zipPath](const QString &created, const QString &error) {
        const bool cancelled = created.isEmpty() && error.isEmpty();
        emit handle->finished(
            cancelled, error.isEmpty() ? QStringList() : QStringList{QFileInfo(zipPath).fileName() + QStringLiteral(": ") + error});
        handle->deleteLater();
        refresh();
    });
    QThreadPool::globalInstance()->start(task);
}

void FilePane::onEditorClosed()
{
    m_model->setAutoRefreshSuspended(false);
}

void FilePane::rememberSelection()
{
    m_keptSelectionPaths.clear();
    m_keptCurrentPath = m_model->filePath(m_view->currentIndex());
    for (const QModelIndex &index : selectedNameIndexes())
        m_keptSelectionPaths.append(m_model->filePath(index));
}

void FilePane::restoreSelection()
{
    if (m_keptSelectionPaths.isEmpty())
        return;

    QItemSelection selection;
    QModelIndex currentIndex;
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const QModelIndex nameIndex = m_model->index(row, FileSystemModel::NameColumn);
        const QString path = m_model->filePath(nameIndex);
        if (!m_keptSelectionPaths.contains(path))
            continue;
        selection.select(nameIndex, nameIndex);
        if (path == m_keptCurrentPath)
            currentIndex = nameIndex;
    }
    m_keptSelectionPaths.clear();
    m_keptCurrentPath.clear();

    if (selection.isEmpty())
        return;
    m_view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    if (currentIndex.isValid()) {
        m_view->setCurrentIndex(currentIndex);
        m_view->scrollTo(currentIndex);
    }
}

void FilePane::renameSelected()
{
    if (changesBlocked()) {
        showReadOnlyNotice(tr("Pane is read-only: rename is blocked."));
        return;
    }

    const auto indexes = selectedNameIndexes();
    if (indexes.size() != 1)
        return;
    m_view->edit(indexes.first());
}

void FilePane::batchRenameSelected()
{
    if (changesBlocked()) {
        showReadOnlyNotice(tr("Pane is read-only: rename is blocked."));
        return;
    }

    const QStringList paths = selectedPaths();
    if (paths.size() < 2)
        return;

    auto *dialog = new BatchRenameDialog(paths, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &BatchRenameDialog::renamed, this, &FilePane::refresh);
    dialog->exec();
}

void FilePane::showChecksums()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;

    auto *dialog = new ChecksumDialog(paths, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void FilePane::deleteSelected()
{
    deleteSelection(/*permanently=*/false);
}

void FilePane::deleteSelection(bool permanently)
{
    // Early exit purely for UX -- don't ask "are you sure?" only to reject
    // it right after. OpsEngine::submit() below is the real, unbypassable
    // enforcement point, this is just avoiding a pointless
    // confirmation dialog on the common direct-action path.
    if (changesBlocked()) {
        showReadOnlyNotice(tr("Pane is read-only: delete is blocked."));
        return;
    }

    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;

    const QString name = QFileInfo(paths.first()).fileName();
    if (permanently) {
        // Always confirmed, whatever the "confirm delete" setting says:
        // there is no Trash to get these back from.
        const QString question = paths.size() == 1
            ? tr("Permanently delete “%1”? This cannot be undone.").arg(name)
            : tr("Permanently delete %1 items? This cannot be undone.").arg(paths.size());
        if (QMessageBox::warning(this, tr("Delete Permanently"), question, QMessageBox::Yes | QMessageBox::No,
                                 QMessageBox::No) != QMessageBox::Yes) {
            return;
        }
    } else if (ViewSettings::instance().confirmDelete()) {
        const QString question = paths.size() == 1 ? tr("Move “%1” to the Trash?").arg(name)
                                                   : tr("Move %1 items to the Trash?").arg(paths.size());
        if (QMessageBox::question(this, tr("Delete"), question) != QMessageBox::Yes)
            return;
    }

    submitDelete(paths, permanently);
}

void FilePane::submitDelete(const QStringList &paths, bool permanently)
{
    FileOpRequest request;
    request.kind = permanently ? FileOpKind::DeletePermanently : FileOpKind::Delete;
    request.sourcePaths = paths;
    request.sourceReadOnly = m_readOnly;

    QString rejection;
    FileOpHandle *handle = OpsEngine::instance().submit(request, &rejection);
    if (!handle) {
        showReadOnlyNotice(rejection);
        return;
    }

    if (permanently) {
        new ProgressDialog(tr("Deleting"), handle, this);
        connect(handle, &FileOpHandle::finished, this, [this](bool, const QStringList &) { refresh(); });
        return;
    }

    // Where there is no Trash (many network and removable drives) moving
    // to it simply fails. Rather than leave it at an error, offer the one
    // thing that can still be done -- explicitly, since it is not the same
    // thing. The progress dialog stays quiet about those failures; this
    // handler reports them, with that offer attached.
    auto *progress = new ProgressDialog(tr("Deleting"), handle, this);
    progress->setReportFailures(false);
    connect(handle, &FileOpHandle::finished, this, [this, paths](bool wasCancelled, const QStringList &failed) {
        refresh();
        if (wasCancelled || failed.isEmpty())
            return;
        QStringList stillThere;
        for (const QString &path : paths) {
            if (failed.contains(QFileInfo(path).fileName()) && QFileInfo::exists(path))
                stillThere.append(path);
        }
        if (stillThere.isEmpty())
            return;
        const QString question =
            tr("%n item(s) could not be moved to the Trash (this location may not have one).\n\n"
               "Delete permanently instead? This cannot be undone.", nullptr, stillThere.size());
        if (QMessageBox::warning(this, tr("Delete"), question, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
            == QMessageBox::Yes) {
            submitDelete(stillThere, /*permanently=*/true);
        }
    });
}

void FilePane::cutSelected()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    if (m_inArchive) {
        showReadOnlyNotice(tr("Pane is read-only: cut is blocked."));
        return;
    }
    FileClipboard::set(paths, /*cut=*/true, m_readOnly);
}

void FilePane::copySelected()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    if (m_inArchive) {
        copyArchiveEntries(paths);
        return;
    }
    FileClipboard::set(paths, /*cut=*/false, m_readOnly);
}

void FilePane::openArchiveEntry(const QString &archiveEntryPath)
{
    QString archive;
    QString inner;
    if (!ArchiveReader::splitArchivePath(archiveEntryPath, &archive, &inner) || inner.isEmpty())
        return;

    auto *task = new ArchiveExtractTask(archive, {inner}, newArchiveTempFolder());
    connect(task, &ArchiveExtractTask::finished, this, [this](const QStringList &topLevel, const QString &error) {
        if (!error.isEmpty() || topLevel.isEmpty()) {
            QMessageBox::warning(this, tr("lvdExplorer"),
                                 error.isEmpty() ? tr("Could not extract the file from the archive.") : error);
            return;
        }
        QDesktopServices::openUrl(QUrl::fromLocalFile(topLevel.first()));
        showNotice(tr("Opened a temporary copy: changes made to it are not saved back into the archive."));
    });
    QThreadPool::globalInstance()->start(task);
}

QStringList FilePane::extractForTransfer(const QStringList &archiveEntryPaths)
{
    QString archive;
    QStringList entries;
    for (const QString &path : archiveEntryPaths) {
        QString inner;
        if (ArchiveReader::splitArchivePath(path, &archive, &inner) && !inner.isEmpty())
            entries.append(inner);
    }
    if (entries.isEmpty())
        return {};

    // The drag needs real files before it can start, so this has to wait
    // for the extraction -- but on a worker thread with a local event loop,
    // so a large entry shows progress and can be cancelled instead of
    // freezing the window.
    FileOpHandle *handle = trackBackgroundJob(tr("Extracting"));
    auto *task = new ArchiveExtractTask(archive, entries, newArchiveTempFolder(), handle->cancelFlag());
    QStringList topLevel;
    QString error;
    QEventLoop loop;
    connect(task, &ArchiveExtractTask::progress, handle, &FileOpHandle::progress);
    connect(task, &ArchiveExtractTask::finished, &loop, [&](const QStringList &paths, const QString &message) {
        topLevel = paths;
        error = message;
        loop.quit();
    });
    QThreadPool::globalInstance()->start(task);
    loop.exec();

    const bool cancelled = handle->isCancelled();
    emit handle->finished(cancelled, error.isEmpty() ? QStringList() : QStringList{error});
    handle->deleteLater();
    return cancelled ? QStringList() : topLevel;
}

void FilePane::copyArchiveEntries(const QStringList &archiveEntryPaths)
{
    QString archive;
    QStringList entries;
    for (const QString &path : archiveEntryPaths) {
        QString inner;
        if (ArchiveReader::splitArchivePath(path, &archive, &inner) && !inner.isEmpty())
            entries.append(inner);
    }
    if (entries.isEmpty())
        return;

    auto *task = new ArchiveExtractTask(archive, entries, newArchiveTempFolder());
    connect(task, &ArchiveExtractTask::finished, this, [this](const QStringList &topLevel, const QString &error) {
        if (!error.isEmpty()) {
            QMessageBox::warning(this, tr("lvdExplorer"), error);
            return;
        }
        if (!topLevel.isEmpty())
            FileClipboard::set(topLevel, /*cut=*/false, /*sourceReadOnly=*/false);
    });
    QThreadPool::globalInstance()->start(task);
}

void FilePane::pasteClipboard()
{
    if (m_inArchive) {
        showReadOnlyNotice(tr("Pane is read-only: paste is blocked."));
        return;
    }

    const FileClipboard::Contents contents = FileClipboard::get();
    if (contents.isEmpty())
        return;

    FileOpRequest request;
    request.kind = contents.cut ? FileOpKind::Move : FileOpKind::Copy;
    request.sourcePaths = contents.paths;
    request.destDir = m_currentPath;
    request.sourceReadOnly = contents.sourceReadOnly;
    request.destReadOnly = m_readOnly;
    request.verify = ViewSettings::instance().verifyAfterCopy();

    QString rejection;
    FileOpHandle *handle = OpsEngine::instance().submit(request, &rejection);
    if (!handle) {
        showReadOnlyNotice(rejection);
        return;
    }

    new ProgressDialog(contents.cut ? tr("Moving") : tr("Copying"), handle, this);
    recordForUndo(handle, contents.cut);
    connect(handle, &FileOpHandle::finished, this, [this, contents](bool wasCancelled, const QStringList &failed) {
        // A completed Cut has nothing left to paste a second time; leaving
        // it on the clipboard would only produce "no longer exists" errors.
        if (contents.cut && !wasCancelled && failed.isEmpty())
            FileClipboard::clearIfStill(contents.paths);
        refresh();
    });
}

void FilePane::setReadOnly(bool readOnly)
{
    m_readOnly = readOnly;
    m_model->setReadOnly(changesBlocked());

    m_readOnlyCheck->blockSignals(true);
    m_readOnlyCheck->setChecked(readOnly);
    m_readOnlyCheck->blockSignals(false);

    updateFrame();
    updateStatusText();
}

void FilePane::setCalculateFolderSizes(bool enabled)
{
    m_calculateFolderSizes = enabled;
    m_model->setCalculateFolderSizes(enabled);

    m_calculateFolderSizesCheck->blockSignals(true);
    m_calculateFolderSizesCheck->setChecked(enabled);
    m_calculateFolderSizesCheck->blockSignals(false);
}

void FilePane::showReadOnlyNotice(const QString &message)
{
    // Both: the tooltip is where the eyes are, the status bar is where it
    // can still be read a moment later.
    QToolTip::showText(QCursor::pos(), message, this);
    showNotice(message);
}

void FilePane::showNotice(const QString &message)
{
    emit statusMessage(message);
    // Back to the regular item/selection text after a few seconds, unless
    // something newer replaced the notice in the meantime.
    const int generation = ++m_noticeGeneration;
    QTimer::singleShot(5000, this, [this, generation] {
        if (generation == m_noticeGeneration)
            emit statusMessage(m_statusText);
    });
}

void FilePane::recordForUndo(FileOpHandle *handle, bool move)
{
    connect(handle, &FileOpHandle::transferred, this, [move](const QStringList &sources, const QStringList &dests) {
        if (!sources.isEmpty())
            UndoManager::instance().record(move ? UndoManager::Kind::Move : UndoManager::Kind::Copy, sources, dests);
    });
}

void FilePane::transferSelectionTo(FilePane *destPane, bool move)
{
    if (!destPane || destPane == this)
        return;
    QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    if (destPane->isBrowsingArchive()) {
        showReadOnlyNotice(tr("The other pane is showing an archive, which cannot be written to."));
        return;
    }
    if (m_inArchive) {
        if (move) {
            showReadOnlyNotice(tr("Pane is read-only: move is blocked."));
            return;
        }
        paths = extractForTransfer(paths);
        if (paths.isEmpty())
            return;
    }
    destPane->handleFilesDropped(paths, destPane->currentPath(), this, /*forceCopy=*/!move, /*forceMove=*/move);
}

void FilePane::updateStatusText()
{
    const int totalCount = m_model->rowCount();
    const QList<QModelIndex> selected = selectedNameIndexes();

    QString text = tr("%1 item(s)").arg(totalCount);
    if (!selected.isEmpty()) {
        qint64 totalBytes = 0;
        bool anySized = false;
        for (const QModelIndex &index : selected) {
            const qint64 size = m_model->sizeOf(index);
            if (size >= 0) {
                totalBytes += size;
                anySized = true;
            }
        }
        text += tr(" — %1 selected").arg(selected.size());
        if (anySized)
            text += tr(" (%1)").arg(QLocale::system().formattedDataSize(totalBytes));
    }
    if (changesBlocked())
        text += tr(" — read-only");
    if (!m_filterEdit->text().isEmpty())
        text += tr(" — filtered");
    if (!m_freeSpaceText.isEmpty())
        text += tr(" — %1 free").arg(m_freeSpaceText);

    m_statusText = text;
    emit statusMessage(text);
}

// Free space is asked for on a worker thread: on an unreachable network
// drive the query can block for a long timeout.
void FilePane::updateFreeSpace()
{
    const int generation = ++m_freeSpaceGeneration;
    QString archive;
    const QString realPath = ArchiveReader::splitArchivePath(m_currentPath, &archive, nullptr) ? archive : m_currentPath;
    QPointer<FilePane> self(this);
    QThreadPool::globalInstance()->start([self, realPath, generation] {
        const QStorageInfo storage(realPath);
        const qint64 bytes = storage.isValid() && storage.isReady() ? storage.bytesAvailable() : -1;
        QMetaObject::invokeMethod(qApp, [self, generation, bytes] {
            if (!self || generation != self->m_freeSpaceGeneration)
                return;
            self->m_freeSpaceText = bytes < 0 ? QString() : QLocale::system().formattedDataSize(bytes);
            self->updateStatusText();
        });
    });
}

TabSessionState FilePane::captureState() const
{
    TabSessionState state;
    state.path = m_currentPath;
    state.headerState = m_view->header()->saveState();
    state.headerColumnCount = FileSystemModel::ColumnCount;
    state.readOnly = m_readOnly;
    state.calculateFolderSizes = m_calculateFolderSizes;
    return state;
}

void FilePane::applyState(const TabSessionState &state)
{
    restoreLocation(state.path);
    if (!state.headerState.isEmpty()) {
        m_view->header()->restoreState(state.headerState);
        // Columns that didn't exist when this state was saved stay hidden
        // (they are opt-in) instead of taking whatever the old blob implies.
        for (int section = state.headerColumnCount; section < FileSystemModel::ColumnCount; ++section)
            m_view->header()->setSectionHidden(section, true);
        // A session saved before columns became freely resizable may have
        // restored the old Stretch-on-Name/stretch-last-section setup;
        // reassert Interactive so a stale save can't silently undo the fix.
        m_view->header()->setSectionResizeMode(QHeaderView::Interactive);
        m_view->header()->setStretchLastSection(false);
    }
    setReadOnly(state.readOnly);
    setCalculateFolderSizes(state.calculateFolderSizes);
    fitNameColumn();
}

void FilePane::navigateToAndSelect(const QString &folderPath, const QString &targetFilePath)
{
    navigateTo(folderPath);
    // Qt::SingleShotConnection auto-disconnects after the first emission,
    // so this doesn't accumulate a stale connection on repeated jumps.
    connect(m_model, &FileSystemModel::scanFinished, this,
            [this, targetFilePath](int, int) { selectPath(targetFilePath); }, Qt::SingleShotConnection);
}

void FilePane::selectPath(const QString &path)
{
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const QModelIndex nameIndex = m_model->index(row, FileSystemModel::NameColumn);
        if (m_model->filePath(nameIndex) != path)
            continue;

        m_view->setCurrentIndex(nameIndex);
        m_view->scrollTo(nameIndex);
        m_view->selectionModel()->select(nameIndex, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        m_view->setFocus();
        break;
    }
}

void FilePane::handleFilesDropped(const QStringList &sourcePaths, const QString &destDir,
                                   FilePane *sourcePane, bool forceCopy, bool forceMove)
{
    if (sourcePaths.isEmpty())
        return;
    if (m_inArchive) {
        showReadOnlyNotice(tr("Pane is read-only: drop is blocked."));
        return;
    }

    // Dropping a folder onto itself or into one of its own subfolders --
    // usually a drag that slipped by a few pixels -- does nothing at all.
    QStringList droppable;
    for (const QString &path : sourcePaths) {
        const QFileInfo info(path);
        if (info.isDir() && FsUtil::isSameOrInside(destDir, path))
            continue;
        droppable.append(path);
    }
    if (droppable.isEmpty())
        return;

    bool useMove;
    if (forceCopy)
        useMove = false;
    else if (forceMove)
        useMove = true;
    else
        // Default convention: move within the same volume, copy across volumes.
        useMove = QStorageInfo(droppable.first()).rootPath() == QStorageInfo(destDir).rootPath();

    FileOpRequest request;
    request.kind = useMove ? FileOpKind::Move : FileOpKind::Copy;
    request.sourcePaths = droppable;
    request.destDir = destDir;
    request.sourceReadOnly = sourcePane && sourcePane->isReadOnly();
    request.destReadOnly = isReadOnly();
    request.verify = ViewSettings::instance().verifyAfterCopy();

    QString rejection;
    FileOpHandle *handle = OpsEngine::instance().submit(request, &rejection);
    if (!handle) {
        showReadOnlyNotice(rejection);
        return;
    }

    new ProgressDialog(useMove ? tr("Moving") : tr("Copying"), handle, this);
    recordForUndo(handle, useMove);

    // The source pane's tab could be closed while this runs in the
    // background (drop and copy/move are no longer synchronous with each
    // other), so guard against it rather than assuming it outlives the job.
    QPointer<FilePane> sourcePaneGuard(sourcePane);
    connect(handle, &FileOpHandle::finished, this, [this, useMove, sourcePaneGuard](bool, const QStringList &) {
        refresh();
        if (useMove && sourcePaneGuard && sourcePaneGuard != this)
            sourcePaneGuard->refresh();
    });
}
