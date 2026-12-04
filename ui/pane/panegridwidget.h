#pragma once

#include "core/session/sessiondata.h"

#include <QHash>
#include <QList>
#include <QWidget>

class QSplitter;
class QVBoxLayout;
class PaneContainer;

enum class GridLayoutMode { OnePane, TwoPanesHorizontal, TwoPanesVertical, FourPanes };

// Arranges 1, 2, or 4 PaneContainers via nested QSplitters. Switching
// layout mode grows/shrinks the container list; containers dropped by a
// shrink are destroyed (their tabs/history are not preserved) 
class PaneGridWidget : public QWidget
{
    Q_OBJECT

public:
    explicit PaneGridWidget(QWidget *parent = nullptr);

    void setLayoutMode(GridLayoutMode mode);
    GridLayoutMode layoutMode() const { return m_mode; }

    // session save/restore Populates/reads only
    // the paneLayout and panes fields of \p data -- window geometry/state
    // is MainWindow's own concern.
    void captureInto(SessionData &data) const;
    // unavailablePaths, if given, collects the saved tab paths that no
    // longer exist (each such tab opens the nearest existing parent).
    void applyFrom(const SessionData &data, QStringList *unavailablePaths = nullptr);

    QList<PaneContainer *> containers() const { return m_containers; }

private:
    static int requiredCount(GridLayoutMode mode);
    static PaneContainer *createContainer();
    void rebuild();
    QVector<QByteArray> splitterStates() const;
    void restoreSplitterStates(const QVector<QByteArray> &states);

    GridLayoutMode m_mode = GridLayoutMode::OnePane;
    QList<PaneContainer *> m_containers;
    QWidget *m_currentRoot = nullptr;
    QVBoxLayout *m_rootLayout = nullptr;
    // The current layout's splitters, outermost first -- the order
    // SessionData::splitterStates is saved and restored in.
    QList<QSplitter *> m_splitters;
    // Divider positions of each layout as the user last left them, so
    // switching 2 panes -> 4 -> 2 doesn't throw the 2-pane split away.
    QHash<int, QVector<QByteArray>> m_rememberedSplitterStates;
};
