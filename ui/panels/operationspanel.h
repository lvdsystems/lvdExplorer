#pragma once

#include <QWidget>

class FileOpHandle;
class QLabel;
class QPushButton;
class QVBoxLayout;

// Every background job in one list: the queued copy/move/delete jobs of
// OpsEngine (running, waiting, paused) and the archive jobs it is told
// about. Each row has its own progress, Pause/Resume and Cancel; finished
// rows stay, with their result, until cleared.
//
// This is an overview next to the per-job ProgressDialog, not a
// replacement for it: with several jobs queued it is the only place that
// shows what is still waiting, and the only one that can pause.
class OperationsPanel : public QWidget
{
    Q_OBJECT

public:
    explicit OperationsPanel(QWidget *parent = nullptr);

    // Jobs that have not finished yet.
    int activeCount() const { return m_activeCount; }

    QSize minimumSizeHint() const override { return QSize(200, 80); }

signals:
    void activeCountChanged(int count);

private:
    void addJob(FileOpHandle *handle, const QString &title, bool pausable);
    void clearFinished();
    void updateEmptyState();

    QVBoxLayout *m_rowsLayout = nullptr;
    QLabel *m_emptyLabel = nullptr;
    QPushButton *m_clearButton = nullptr;
    int m_activeCount = 0;
};
