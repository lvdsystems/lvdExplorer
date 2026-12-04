#include "core/ops/fileophandle.h"
#include "core/ops/fileoprequest.h"
#include "core/ops/opsengine.h"
#include "ui/dialogs/foldercomparedialog.h"
#include "ui/finder/finderpanel.h"
#include "ui/pane/filepane.h"
#include "ui/pane/panecontainer.h"
#include "ui/pane/panegridwidget.h"
#include "ui/panels/foldertreepanel.h"
#include "ui/panels/operationspanel.h"
#include "ui/panels/previewpanel.h"
#include "ui/dialogs/settingsdialog.h"
#include "ui/shortcuts/shortcuteditorwidget.h"
#include "ui/shortcuts/shortcutmanager.h"
#include "ui/widgets/breadcrumbbar.h"

#include <QCoreApplication>
#include <QDir>
#include <QAction>
#include <QImage>
#include <QKeySequenceEdit>
#include <QSettings>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QCheckBox>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>

// Guards the "window can't be made smaller" bug: a pane's minimum width
// used to follow the path it was showing (the breadcrumb's buttons), and
// through the tab widget and the splitters that became the minimum width of
// the whole window.
class LayoutTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void breadcrumbMinimumWidthIgnoresPathLength();
    void breadcrumbFoldsLeadingSegmentsWhenNarrow();
    void breadcrumbSplitsUncShareAsOneRoot();
    void paneMinimumSizeIgnoresDeepPaths();
    void gridMinimumWidthStaysSmallInEveryLayout();
    void splittersDoNotCollapsePanes();
    void splitterStateRoundTripsThroughSession();
    void missingSessionFolderFallsBackToParent();
    void closingTheLastTabKeepsOneTab();
    void dockPanelsStayNarrow();
    void operationsPanelTracksJobs();
    void previewPanelShowsTextAndImages();
    void paneReportsItsCurrentItem();
    void compareDialogCopiesMissingFilesAcross();
    void shortcutEditsArePendingUntilApplied();
    void shortcutConflictIsRefused();
    void settingsDialogAppliesShortcutsOnlyOnOk();

private:
    static QString makeDeepPath(const QTemporaryDir &dir);
};

void LayoutTest::initTestCase()
{
    // Nothing here may read or write the real app's saved settings.
    QCoreApplication::setOrganizationName(QStringLiteral("lvdExplorerTests"));
    QCoreApplication::setApplicationName(QStringLiteral("LayoutTest"));
}

QString LayoutTest::makeDeepPath(const QTemporaryDir &dir)
{
    QString path = dir.path();
    for (int i = 0; i < 8; ++i)
        path += QStringLiteral("/a-rather-long-folder-name-%1").arg(i);
    QDir().mkpath(path);
    return path;
}

void LayoutTest::breadcrumbMinimumWidthIgnoresPathLength()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    BreadcrumbBar bar;
    bar.setPath(dir.path());
    const int shallow = bar.minimumSizeHint().width();
    bar.setPath(makeDeepPath(dir));
    QCOMPARE(bar.minimumSizeHint().width(), shallow);
    QVERIFY(shallow <= 100);
    QCOMPARE(bar.sizePolicy().horizontalPolicy(), QSizePolicy::Ignored);
}

void LayoutTest::breadcrumbFoldsLeadingSegmentsWhenNarrow()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString deep = makeDeepPath(dir);

    BreadcrumbBar bar;
    bar.setPath(deep);
    bar.resize(260, 30);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));

    // Everything visible must fit in the width the bar actually has, and
    // the current folder must be among it.
    int visibleWidth = 0;
    bool lastSegmentVisible = false;
    const QList<QToolButton *> buttons = bar.findChildren<QToolButton *>();
    for (QToolButton *button : buttons) {
        if (!button->isVisible())
            continue;
        visibleWidth += button->width();
        if (button->toolTip() == QDir::toNativeSeparators(deep))
            lastSegmentVisible = true;
    }
    QVERIFY(lastSegmentVisible);
    QVERIFY2(visibleWidth <= bar.width(), qPrintable(QStringLiteral("%1 > %2").arg(visibleWidth).arg(bar.width())));

    // Given room, every segment shows again.
    bar.resize(4000, 30);
    QTest::qWait(50);
    int hidden = 0;
    for (QToolButton *button : buttons) {
        if (!button->isVisible() && button->text() != QStringLiteral("…"))
            ++hidden;
    }
    QCOMPARE(hidden, 0);
}

void LayoutTest::breadcrumbSplitsUncShareAsOneRoot()
{
    const auto segments = BreadcrumbBar::splitPathSegments(QStringLiteral("//server/share/folder/sub"));
    QCOMPARE(segments.size(), 3);
    // "//server" alone is not a folder; the share is the root.
    QCOMPARE(segments.at(0).second, QStringLiteral("//server/share"));
    QCOMPARE(segments.at(1).second, QStringLiteral("//server/share/folder"));
    QCOMPARE(segments.at(2).second, QStringLiteral("//server/share/folder/sub"));

    const auto drive = BreadcrumbBar::splitPathSegments(QStringLiteral("C:/Users/me"));
    QCOMPARE(drive.size(), 3);
    QCOMPARE(drive.at(0).second, QStringLiteral("C:/"));
    QCOMPARE(drive.at(2).second, QStringLiteral("C:/Users/me"));
}

void LayoutTest::paneMinimumSizeIgnoresDeepPaths()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    FilePane pane;
    const QSize before = pane.minimumSizeHint();
    pane.navigateTo(makeDeepPath(dir));
    QCOMPARE(pane.minimumSizeHint(), before);
    QVERIFY(before.width() <= 260);
}

void LayoutTest::gridMinimumWidthStaysSmallInEveryLayout()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString deep = makeDeepPath(dir);

    PaneGridWidget grid;
    for (const GridLayoutMode mode : {GridLayoutMode::OnePane, GridLayoutMode::TwoPanesHorizontal,
                                      GridLayoutMode::TwoPanesVertical, GridLayoutMode::FourPanes}) {
        grid.setLayoutMode(mode);
        const QList<PaneContainer *> containers = grid.containers();
        for (PaneContainer *container : containers) {
            // A deep path in the foreground tab and another in a
            // background tab: both used to count towards the minimum.
            container->currentPane()->navigateTo(deep);
            container->openTab(deep);
            container->setCurrentIndex(0);
        }
        grid.resize(1200, 800);
        grid.show();
        QVERIFY(QTest::qWaitForWindowExposed(&grid));

        const int panesAcross = (mode == GridLayoutMode::TwoPanesHorizontal || mode == GridLayoutMode::FourPanes) ? 2 : 1;
        const int limit = panesAcross * 300;
        QVERIFY2(grid.minimumSizeHint().width() <= limit,
                 qPrintable(QStringLiteral("layout %1: minimum width %2 > %3")
                                .arg(static_cast<int>(mode))
                                .arg(grid.minimumSizeHint().width())
                                .arg(limit)));

        // And it really can be made that small.
        grid.resize(limit, 400);
        QTest::qWait(50);
        QCOMPARE(grid.width(), limit);
    }
}

void LayoutTest::splittersDoNotCollapsePanes()
{
    PaneGridWidget grid;
    grid.setLayoutMode(GridLayoutMode::FourPanes);
    const QList<QSplitter *> splitters = grid.findChildren<QSplitter *>();
    QCOMPARE(splitters.size(), 3);
    for (QSplitter *splitter : splitters)
        QVERIFY(!splitter->childrenCollapsible());
}

void LayoutTest::splitterStateRoundTripsThroughSession()
{
    PaneGridWidget grid;
    grid.setLayoutMode(GridLayoutMode::TwoPanesHorizontal);
    grid.resize(1000, 600);
    grid.show();
    QVERIFY(QTest::qWaitForWindowExposed(&grid));

    auto *splitter = grid.findChild<QSplitter *>();
    QVERIFY(splitter);
    splitter->setSizes({700, 300});
    QTest::qWait(50);
    const QList<int> saved = splitter->sizes();
    QVERIFY(saved.at(0) > saved.at(1) * 2);

    SessionData data;
    grid.captureInto(data);
    QCOMPARE(data.splitterStates.size(), 1);

    PaneGridWidget restored;
    restored.resize(1000, 600);
    restored.applyFrom(data);
    restored.show();
    QVERIFY(QTest::qWaitForWindowExposed(&restored));
    QTest::qWait(50);
    auto *restoredSplitter = restored.findChild<QSplitter *>();
    QVERIFY(restoredSplitter);
    const QList<int> sizes = restoredSplitter->sizes();
    QVERIFY2(sizes.at(0) > sizes.at(1) * 2,
             qPrintable(QStringLiteral("%1 / %2").arg(sizes.at(0)).arg(sizes.at(1))));
}

void LayoutTest::missingSessionFolderFallsBackToParent()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir().mkpath(dir.path() + QStringLiteral("/still-here")));

    SessionData data;
    data.paneLayout = QStringLiteral("1");
    PaneSessionState pane;
    TabSessionState tab;
    tab.path = dir.path() + QStringLiteral("/still-here/removed/deeper");
    pane.tabs.append(tab);
    data.panes.append(pane);

    PaneGridWidget grid;
    QStringList unavailable;
    grid.applyFrom(data, &unavailable);

    QCOMPARE(unavailable, QStringList{tab.path});
    QCOMPARE(QDir::cleanPath(grid.containers().first()->currentPane()->currentPath()),
             QDir::cleanPath(dir.path() + QStringLiteral("/still-here")));
}

void LayoutTest::closingTheLastTabKeepsOneTab()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    PaneContainer container;
    container.currentPane()->navigateTo(dir.path());
    container.openTab(dir.path());
    QCOMPARE(container.count(), 2);

    container.closeTab(1);
    QCOMPARE(container.count(), 1);
    container.closeTab(0);
    QCOMPARE(container.count(), 1);
    // The last tab goes home instead of disappearing.
    QCOMPARE(QDir::cleanPath(container.currentPane()->currentPath()), QDir::cleanPath(QDir::homePath()));
}

void LayoutTest::dockPanelsStayNarrow()
{
    // Docks take their minimum width out of the panes' share of the
    // window, so each has to be able to get small.
    FinderPanel finder;
    QVERIFY(finder.minimumSizeHint().width() <= 220);
    FolderTreePanel tree;
    QVERIFY(tree.minimumSizeHint().width() <= 160);
    PreviewPanel preview;
    QVERIFY(preview.minimumSizeHint().width() <= 160);
    OperationsPanel operations;
    QVERIFY(operations.minimumSizeHint().width() <= 220);

    // And the layouts inside really fit in that.
    finder.resize(finder.minimumSizeHint());
    finder.show();
    QVERIFY(QTest::qWaitForWindowExposed(&finder));
    QVERIFY2(finder.width() <= 240, qPrintable(QString::number(finder.width())));
}

void LayoutTest::operationsPanelTracksJobs()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    QFile file(srcDir.filePath(QStringLiteral("a.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
    file.close();

    OperationsPanel panel;
    QCOMPARE(panel.activeCount(), 0);

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {file.fileName()};
    request.destDir = dstDir.path();
    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    QCOMPARE(panel.activeCount(), 1);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(panel.activeCount(), 0);

    // The finished row is still listed, and "Clear Finished" removes it.
    QPushButton *clear = nullptr;
    const QList<QPushButton *> buttons = panel.findChildren<QPushButton *>();
    for (QPushButton *button : buttons) {
        if (button->text() == OperationsPanel::tr("Clear Finished"))
            clear = button;
    }
    QVERIFY(clear);
    QVERIFY(clear->isEnabled());
    clear->click();
    QVERIFY(!clear->isEnabled());
}

void LayoutTest::previewPanelShowsTextAndImages()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString textPath = dir.filePath(QStringLiteral("notes.txt"));
    QFile text(textPath);
    QVERIFY(text.open(QIODevice::WriteOnly));
    text.write("first line of the notes");
    text.close();
    const QString imagePath = dir.filePath(QStringLiteral("picture.png"));
    QImage image(40, 20, QImage::Format_RGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(imagePath));

    PreviewPanel panel;
    panel.resize(300, 300);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    auto *textView = panel.findChild<QPlainTextEdit *>();
    QVERIFY(textView);
    panel.setPath(textPath);
    QTRY_VERIFY_WITH_TIMEOUT(textView->isVisible() && textView->toPlainText().contains(QStringLiteral("first line")),
                             5000);

    panel.setPath(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(!textView->isVisible(), 5000);
    bool sawDimensions = false;
    const QList<QLabel *> labels = panel.findChildren<QLabel *>();
    for (const QLabel *label : labels)
        sawDimensions = sawDimensions || label->text().contains(QStringLiteral("40 × 20"));
    QVERIFY(sawDimensions);

    // A selection that moves on before the worker is done must not leave
    // the earlier file's preview behind.
    panel.setPath(textPath);
    panel.setPath(QString());
    QTest::qWait(500);
    QVERIFY(!textView->isVisible());
}

void LayoutTest::paneReportsItsCurrentItem()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile file(dir.filePath(QStringLiteral("only.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    FilePane pane;
    pane.navigateTo(dir.path());
    QSignalSpy currentSpy(&pane, &FilePane::currentItemChanged);
    QTRY_VERIFY_WITH_TIMEOUT(pane.statusText().startsWith(QStringLiteral("1 ")), 5000);
    QVERIFY(pane.currentItemPath().isEmpty());

    pane.selectPath(file.fileName());
    QCOMPARE(QDir::cleanPath(pane.currentItemPath()), QDir::cleanPath(file.fileName()));
    QVERIFY(currentSpy.count() >= 1);
}

void LayoutTest::compareDialogCopiesMissingFilesAcross()
{
    QTemporaryDir dirA, dirB;
    QVERIFY(dirA.isValid() && dirB.isValid());
    QVERIFY(QDir(dirA.path()).mkpath(QStringLiteral("sub/deeper")));
    QVERIFY(QDir(dirB.path()).mkdir(QStringLiteral("sub")));
    for (const QString &name : {QStringLiteral("top.txt"), QStringLiteral("sub/deeper/nested.txt")}) {
        QFile file(dirA.path() + QLatin1Char('/') + name);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("from A");
    }

    FolderCompareDialog dialog(dirA.path(), dirB.path());
    auto *table = dialog.findChild<QTableWidget *>();
    QVERIFY(table);
    // Not recursive: "sub" is on both sides, only top.txt is missing in B.
    QTRY_COMPARE_WITH_TIMEOUT(table->rowCount(), 2, 5000);

    QCheckBox *recursive = nullptr;
    const QList<QCheckBox *> checks = dialog.findChildren<QCheckBox *>();
    for (QCheckBox *check : checks) {
        if (check->text() == FolderCompareDialog::tr("Include subfolders"))
            recursive = check;
    }
    QVERIFY(recursive);
    recursive->setChecked(true);
    QPushButton *compare = nullptr;
    QPushButton *copyToB = nullptr;
    const QList<QPushButton *> buttons = dialog.findChildren<QPushButton *>();
    for (QPushButton *button : buttons) {
        if (button->text() == FolderCompareDialog::tr("Compare"))
            compare = button;
        if (button->text() == FolderCompareDialog::tr("Copy Selected to B →"))
            copyToB = button;
    }
    QVERIFY(compare && copyToB);
    compare->click();
    // "sub/deeper" (a folder only in A, one row) and "top.txt".
    QTRY_VERIFY_WITH_TIMEOUT(table->rowCount() == 2 && table->item(0, 0)
                                 && table->item(0, 0)->text().startsWith(QStringLiteral("sub/deeper")),
                             5000);

    QVERIFY(!copyToB->isEnabled());
    table->selectAll();
    QVERIFY(copyToB->isEnabled());
    copyToB->click();

    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(dirB.path() + QStringLiteral("/top.txt"))
                                 && QFile::exists(dirB.path() + QStringLiteral("/sub/deeper/nested.txt")),
                             10000);
    // Nothing left to report once the dialog has compared again.
    QTRY_COMPARE_WITH_TIMEOUT(table->rowCount(), 2, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(table->isRowHidden(0) && table->isRowHidden(1), 10000);
    // A is untouched.
    QVERIFY(QFile::exists(dirA.path() + QStringLiteral("/top.txt")));
}

namespace {

// The editor for the action with this description, via the table's rows.
QKeySequenceEdit *shortcutEditorFor(QWidget *root, const QString &description)
{
    auto *table = root->findChild<QTableWidget *>();
    if (!table)
        return nullptr;
    for (int row = 0; row < table->rowCount(); ++row) {
        if (table->item(row, 0) && table->item(row, 0)->text() == description)
            return qobject_cast<QKeySequenceEdit *>(table->cellWidget(row, 1));
    }
    return nullptr;
}

void typeShortcut(QKeySequenceEdit *editor, const QString &sequence)
{
    editor->setKeySequence(QKeySequence(sequence));
    emit editor->editingFinished();
}

} // namespace

void LayoutTest::shortcutEditsArePendingUntilApplied()
{
    QAction action;
    ShortcutManager &manager = ShortcutManager::instance();
    manager.registerAction(&action, QStringLiteral("test.pending"), QStringLiteral("Test Pending"),
                           QKeySequence(QStringLiteral("Ctrl+Alt+F1")));

    ShortcutEditorWidget widget;
    QKeySequenceEdit *editor = shortcutEditorFor(&widget, QStringLiteral("Test Pending"));
    QVERIFY(editor);
    QVERIFY(!widget.hasPendingChanges());

    typeShortcut(editor, QStringLiteral("Ctrl+Alt+F2"));
    QVERIFY(widget.hasPendingChanges());
    // Nothing has reached the action yet: Cancel must be able to cancel.
    QCOMPARE(action.shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+F1")));

    widget.apply();
    QCOMPARE(action.shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+F2")));
    QCOMPARE(manager.shortcutFor(QStringLiteral("test.pending")), QKeySequence(QStringLiteral("Ctrl+Alt+F2")));
    QVERIFY(!widget.hasPendingChanges());

    // Clearing is a valid choice, and it sticks.
    typeShortcut(editor, QString());
    widget.apply();
    QVERIFY(action.shortcut().isEmpty());

    manager.resetToDefault(QStringLiteral("test.pending"));
}

void LayoutTest::shortcutConflictIsRefused()
{
    QAction first;
    QAction second;
    ShortcutManager &manager = ShortcutManager::instance();
    manager.registerAction(&first, QStringLiteral("test.first"), QStringLiteral("Test First"),
                           QKeySequence(QStringLiteral("Ctrl+Alt+F3")));
    manager.registerAction(&second, QStringLiteral("test.second"), QStringLiteral("Test Second"),
                           QKeySequence(QStringLiteral("Ctrl+Alt+F4")));

    ShortcutEditorWidget widget;
    QKeySequenceEdit *firstEditor = shortcutEditorFor(&widget, QStringLiteral("Test First"));
    QKeySequenceEdit *secondEditor = shortcutEditorFor(&widget, QStringLiteral("Test Second"));
    QVERIFY(firstEditor && secondEditor);

    // Taking the other action's key is refused, the editor goes back, and
    // the reason names the action that has it.
    typeShortcut(secondEditor, QStringLiteral("Ctrl+Alt+F3"));
    QCOMPARE(secondEditor->keySequence(), QKeySequence(QStringLiteral("Ctrl+Alt+F4")));
    QVERIFY(!widget.hasPendingChanges());
    bool explained = false;
    const QList<QLabel *> labels = widget.findChildren<QLabel *>();
    for (const QLabel *label : labels)
        explained = explained || label->text().contains(QStringLiteral("Test First"));
    QVERIFY(explained);

    // Conflicts are judged against the pending state: once the first
    // action has moved away, its old key is free in the same session.
    typeShortcut(firstEditor, QStringLiteral("Ctrl+Alt+F5"));
    typeShortcut(secondEditor, QStringLiteral("Ctrl+Alt+F3"));
    QCOMPARE(secondEditor->keySequence(), QKeySequence(QStringLiteral("Ctrl+Alt+F3")));
    widget.apply();
    QCOMPARE(first.shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+F5")));
    QCOMPARE(second.shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+F3")));

    manager.resetToDefault(QStringLiteral("test.first"));
    manager.resetToDefault(QStringLiteral("test.second"));
}

void LayoutTest::settingsDialogAppliesShortcutsOnlyOnOk()
{
    QAction action;
    ShortcutManager &manager = ShortcutManager::instance();
    manager.registerAction(&action, QStringLiteral("test.dialog"), QStringLiteral("Test Dialog"),
                           QKeySequence(QStringLiteral("Ctrl+Alt+F6")));

    {
        SettingsDialog dialog(SettingsDialog::Page::Shortcuts);
        QKeySequenceEdit *editor = shortcutEditorFor(&dialog, QStringLiteral("Test Dialog"));
        QVERIFY(editor);
        typeShortcut(editor, QStringLiteral("Ctrl+Alt+F7"));
        dialog.reject();
    }
    QCOMPARE(action.shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+F6")));

    {
        SettingsDialog dialog(SettingsDialog::Page::Shortcuts);
        QKeySequenceEdit *editor = shortcutEditorFor(&dialog, QStringLiteral("Test Dialog"));
        QVERIFY(editor);
        typeShortcut(editor, QStringLiteral("Ctrl+Alt+F7"));
        dialog.accept();
    }
    QCOMPARE(action.shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+F7")));

    manager.resetToDefault(QStringLiteral("test.dialog"));
    QSettings().clear(); // the isolated test settings, see initTestCase()
}

QTEST_MAIN(LayoutTest)
#include "layouttest.moc"
