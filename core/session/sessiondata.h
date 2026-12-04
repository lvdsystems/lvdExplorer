#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

// Plain data captured from/applied to the UI tree (MainWindow -> grid ->
// PaneContainer -> FilePane). Kept free of any UI dependency so it stays
// in core/ and is trivially (de)serializable

struct TabSessionState
{
    QString path;
    // QHeaderView::saveState()/restoreState() blob: covers column widths,
    // order, visibility, *and* the sort indicator (section + direction) in
    // one round-trippable value, so there's no separate sortColumn/Order.
    QByteArray headerState;
    // How many columns the view had when headerState was saved. Columns
    // added in later versions are then known to be new (and stay hidden)
    // rather than being shown with whatever the old blob implies.
    int headerColumnCount = 4;
    bool readOnly = false;
    bool calculateFolderSizes = false;
};

struct PaneSessionState
{
    int activeTab = 0;
    QVector<TabSessionState> tabs;
};

struct WindowSessionState
{
    QByteArray geometry;
    QByteArray state;
};

struct SessionData
{
    WindowSessionState window;
    QString paneLayout; // see GridLayoutMode <-> string mapping in panegridwidget.cpp
    QVector<PaneSessionState> panes;
    // QSplitter::saveState() blobs, outermost splitter first (see
    // PaneGridWidget). Empty in sessions saved before this existed, which
    // then get the default even split.
    QVector<QByteArray> splitterStates;
};
