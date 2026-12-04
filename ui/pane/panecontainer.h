#pragma once

#include "core/session/sessiondata.h"

#include <QTabWidget>

class FilePane;

// One grid cell: a tab bar of independent FilePane instances, each with
// its own history/path/read-only state. PaneGridWidget arranges one or
// more of these into the 1/2/4-pane layouts.
class PaneContainer : public QTabWidget
{
    Q_OBJECT

public:
    explicit PaneContainer(QWidget *parent = nullptr);

    // Called by PaneTabBar (its own tab bar or another pane's) when a tab
    // drag lands here. sourceIndex is the dragged tab's index within
    // \p source; destIndex is where it was dropped in this container's bar
    // (-1 meaning "at the end").
    void receiveTab(PaneContainer *source, int sourceIndex, int destIndex);

    PaneSessionState captureState() const;
    // unavailablePaths, if given, collects saved paths that no longer
    // exist; those tabs open the nearest existing parent instead.
    void applyState(const PaneSessionState &state, QStringList *unavailablePaths = nullptr);

    FilePane *currentPane() const;
    // Opens path in a new tab and makes it current.
    FilePane *openTab(const QString &path);

public slots:
    // Also reachable from PaneTabBar: double-clicking empty space on the
    // tab bar (not on an existing tab) opens a new tab the same way the
    // corner "+" button does.
    void addNewTab();

    // Closing the only tab doesn't remove it (a pane always shows
    // something): it goes back to the home folder instead.
    void closeTab(int index);
    void closeCurrentTab();
    void duplicateTab(int index);
    void closeOtherTabs(int index);
    void closeTabsToTheRight(int index);

signals:
    // "Open in other pane" from the tab menu; MainWindow knows which pane
    // the other one is.
    void openInOtherPaneRequested(const QString &path);

private:
    FilePane *createPane(const QString &initialPath, bool *exactLocation = nullptr);
    void updateTabLabel(FilePane *pane);
};
