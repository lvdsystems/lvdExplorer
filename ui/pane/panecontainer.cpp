#include "ui/pane/panecontainer.h"

#include "ui/pane/filepane.h"
#include "ui/pane/panetabbar.h"

#include <QDir>
#include <QFileInfo>
#include <QToolButton>

PaneContainer::PaneContainer(QWidget *parent)
    : QTabWidget(parent)
{
    // Replaces QTabBar's own drag handling entirely -- PaneTabBar supports
    // both in-place reordering and moving a tab to a different pane.
    setTabBar(new PaneTabBar(this, this));
    setTabsClosable(true);
    setDocumentMode(true);

    auto *addButton = new QToolButton(this);
    addButton->setText(QStringLiteral("+"));
    addButton->setAutoRaise(true);
    addButton->setToolTip(tr("New tab"));
    connect(addButton, &QToolButton::clicked, this, &PaneContainer::addNewTab);
    setCornerWidget(addButton, Qt::TopRightCorner);

    connect(this, &QTabWidget::tabCloseRequested, this, &PaneContainer::closeTab);

    createPane(QDir::homePath());
}

FilePane *PaneContainer::createPane(const QString &initialPath, bool *exactLocation)
{
    auto *pane = new FilePane(this);
    const int index = addTab(pane, tr("New Tab"));
    connect(pane, &FilePane::pathChanged, this, [this, pane] { updateTabLabel(pane); });
    setCurrentIndex(index);
    // restoreLocation(), not navigateTo(): a path that has gone away opens
    // its nearest existing parent instead of an error dialog and an empty
    // tab.
    const bool exact = pane->restoreLocation(initialPath);
    if (exactLocation)
        *exactLocation = exact;
    return pane;
}

FilePane *PaneContainer::currentPane() const
{
    return qobject_cast<FilePane *>(currentWidget());
}

FilePane *PaneContainer::openTab(const QString &path)
{
    FilePane *pane = createPane(path);
    pane->focusView();
    return pane;
}

void PaneContainer::updateTabLabel(FilePane *pane)
{
    const int index = indexOf(pane);
    if (index < 0)
        return;

    const QString path = pane->currentPath();
    QString label = QFileInfo(path).fileName();
    if (label.isEmpty())
        label = QDir::toNativeSeparators(path); // e.g. a drive root like "C:/"

    setTabText(index, label);
    setTabToolTip(index, QDir::toNativeSeparators(path));
}

void PaneContainer::receiveTab(PaneContainer *source, int sourceIndex, int destIndex)
{
    if (!source || sourceIndex < 0 || sourceIndex >= source->count())
        return;

    if (source == this) {
        tabBar()->moveTab(sourceIndex, destIndex < 0 ? count() - 1 : destIndex);
        return;
    }

    auto *pane = qobject_cast<FilePane *>(source->widget(sourceIndex));
    if (!pane)
        return;

    const QString tabText = source->tabText(sourceIndex);
    const QString tabTooltip = source->tabToolTip(sourceIndex);

    if (source->count() <= 1)
        source->createPane(QDir::homePath()); // keep the source pane non-empty

    QObject::disconnect(pane, &FilePane::pathChanged, source, nullptr);
    source->removeTab(source->indexOf(pane));
    pane->setParent(this);

    const int insertIndex = destIndex < 0 ? count() : destIndex;
    insertTab(insertIndex, pane, tabText);
    setTabToolTip(insertIndex, tabTooltip);
    setCurrentIndex(insertIndex);
    connect(pane, &FilePane::pathChanged, this, [this, pane] { updateTabLabel(pane); });
}

PaneSessionState PaneContainer::captureState() const
{
    PaneSessionState state;
    state.activeTab = currentIndex();
    for (int i = 0; i < count(); ++i) {
        if (auto *pane = qobject_cast<FilePane *>(widget(i)))
            state.tabs.append(pane->captureState());
    }
    return state;
}

void PaneContainer::applyState(const PaneSessionState &state, QStringList *unavailablePaths)
{
    while (count() > 0) {
        QWidget *tabWidget = widget(0);
        removeTab(0);
        delete tabWidget;
    }

    if (state.tabs.isEmpty()) {
        createPane(QDir::homePath());
        return;
    }

    for (const TabSessionState &tabState : state.tabs) {
        // createPane() already navigates to tabState.path; applyState()'s
        // own navigateTo() call is then a harmless no-op (same path), and
        // goes on to restore header/sort/read-only state.
        bool exact = true;
        FilePane *pane = createPane(tabState.path, &exact);
        if (!exact && unavailablePaths)
            unavailablePaths->append(tabState.path);
        pane->applyState(tabState);
    }

    setCurrentIndex(qBound(0, state.activeTab, count() - 1));
}

void PaneContainer::addNewTab()
{
    auto *current = qobject_cast<FilePane *>(currentWidget());
    const QString path = current ? current->currentPath() : QDir::homePath();
    createPane(path);
}

void PaneContainer::closeTab(int index)
{
    if (index < 0 || index >= count())
        return;
    if (count() <= 1) {
        if (auto *pane = qobject_cast<FilePane *>(widget(index)))
            pane->navigateTo(QDir::homePath());
        return;
    }

    QWidget *tabWidget = widget(index);
    removeTab(index);
    tabWidget->deleteLater();
}

void PaneContainer::closeCurrentTab()
{
    closeTab(currentIndex());
}

void PaneContainer::duplicateTab(int index)
{
    auto *source = qobject_cast<FilePane *>(widget(index));
    if (!source)
        return;
    const TabSessionState state = source->captureState();
    FilePane *copy = createPane(state.path);
    copy->applyState(state);
    tabBar()->moveTab(indexOf(copy), index + 1);
    setCurrentWidget(copy);
}

void PaneContainer::closeOtherTabs(int index)
{
    QWidget *keep = widget(index);
    if (!keep)
        return;
    for (int i = count() - 1; i >= 0; --i) {
        if (widget(i) != keep)
            closeTab(i);
    }
}

void PaneContainer::closeTabsToTheRight(int index)
{
    for (int i = count() - 1; i > index; --i)
        closeTab(i);
}
