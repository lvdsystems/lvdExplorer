#include "ui/pane/panetabbar.h"

#include "ui/pane/panecontainer.h"

#include "ui/pane/filepane.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QCoreApplication>
#include <QDataStream>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>

namespace {
// Same-process-only: carries a pointer back to the source PaneContainer so
// the drop handler knows which pane (and tab index) to pull the FilePane
// out of. Never meaningful outside this app, same convention as
// FileTreeView's source-pane marker.
const char *kTabMimeType = "application/x-lvdexplorer-tab";
}

PaneTabBar::PaneTabBar(PaneContainer *owner, QWidget *parent)
    : QTabBar(parent)
    , m_owner(owner)
{
    setAcceptDrops(true);
}

void PaneTabBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_dragStartPos = event->position().toPoint();
        m_dragArmed = true;
    }
    QTabBar::mousePressEvent(event);
}

void PaneTabBar::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragArmed || !(event->buttons() & Qt::LeftButton)) {
        QTabBar::mouseMoveEvent(event);
        return;
    }

    if ((event->position().toPoint() - m_dragStartPos).manhattanLength() < QApplication::startDragDistance()) {
        QTabBar::mouseMoveEvent(event);
        return;
    }

    m_dragArmed = false;

    const int index = tabAt(m_dragStartPos);
    if (index < 0)
        return;

    QByteArray payload;
    QDataStream stream(&payload, QIODevice::WriteOnly);
    // Process id first: see dropEvent().
    stream << qint64(QCoreApplication::applicationPid()) << reinterpret_cast<quintptr>(m_owner) << index;

    auto *mimeData = new QMimeData;
    mimeData->setData(QString::fromLatin1(kTabMimeType), payload);

    auto *drag = new QDrag(this);
    drag->setMimeData(mimeData);
    drag->exec(Qt::MoveAction);
}

void PaneTabBar::mouseDoubleClickEvent(QMouseEvent *event)
{
    // Only on empty space, not on an existing tab -- matches the browser
    // convention (Chrome/Firefox) this is modeled on, and leaves
    // double-clicking an actual tab alone rather than overloading it with
    // a second meaning.
    if (event->button() == Qt::LeftButton && tabAt(event->position().toPoint()) < 0) {
        m_owner->addNewTab();
        return;
    }
    QTabBar::mouseDoubleClickEvent(event);
}

void PaneTabBar::mouseReleaseEvent(QMouseEvent *event)
{
    // Middle click closes the tab under the cursor, as in a browser.
    if (event->button() == Qt::MiddleButton) {
        const int index = tabAt(event->position().toPoint());
        if (index >= 0) {
            m_owner->closeTab(index);
            return;
        }
    }
    QTabBar::mouseReleaseEvent(event);
}

void PaneTabBar::contextMenuEvent(QContextMenuEvent *event)
{
    const int index = tabAt(event->pos());
    QMenu menu(this);
    QAction *newTab = menu.addAction(tr("New Tab"));
    QAction *duplicate = nullptr;
    QAction *openInOther = nullptr;
    QAction *close = nullptr;
    QAction *closeOthers = nullptr;
    QAction *closeRight = nullptr;
    if (index >= 0) {
        duplicate = menu.addAction(tr("Duplicate Tab"));
        openInOther = menu.addAction(tr("Open in Other Pane"));
        menu.addSeparator();
        close = menu.addAction(tr("Close Tab"));
        closeOthers = menu.addAction(tr("Close Other Tabs"));
        closeOthers->setEnabled(count() > 1);
        closeRight = menu.addAction(tr("Close Tabs to the Right"));
        closeRight->setEnabled(index < count() - 1);
    }

    QAction *chosen = menu.exec(event->globalPos());
    if (!chosen)
        return;
    if (chosen == newTab) {
        m_owner->addNewTab();
    } else if (chosen == duplicate) {
        m_owner->duplicateTab(index);
    } else if (chosen == openInOther) {
        if (auto *pane = qobject_cast<FilePane *>(m_owner->widget(index)))
            emit m_owner->openInOtherPaneRequested(pane->currentPath());
    } else if (chosen == close) {
        m_owner->closeTab(index);
    } else if (chosen == closeOthers) {
        m_owner->closeOtherTabs(index);
    } else if (chosen == closeRight) {
        m_owner->closeTabsToTheRight(index);
    }
}

void PaneTabBar::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasFormat(QString::fromLatin1(kTabMimeType)))
        event->acceptProposedAction();
}

void PaneTabBar::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasFormat(QString::fromLatin1(kTabMimeType)))
        event->acceptProposedAction();
}

void PaneTabBar::dropEvent(QDropEvent *event)
{
    const QByteArray payload = event->mimeData()->data(QString::fromLatin1(kTabMimeType));
    QDataStream stream(payload);
    qint64 pid = 0;
    quintptr ownerPtr = 0;
    int sourceIndex = -1;
    stream >> pid >> ownerPtr >> sourceIndex;

    // A tab dragged from another lvdExplorer process carries a pointer
    // that means nothing here; a tab can only move within one window.
    auto *sourceContainer = reinterpret_cast<PaneContainer *>(ownerPtr);
    if (stream.status() != QDataStream::Ok || pid != QCoreApplication::applicationPid() || !sourceContainer) {
        event->ignore();
        return;
    }

    const int dropIndex = tabAt(event->position().toPoint());
    m_owner->receiveTab(sourceContainer, sourceIndex, dropIndex);
    event->acceptProposedAction();
}
