#pragma once

#include "core/ops/fileophandle.h"
#include "core/ops/fileoprequest.h"

#include <QObject>
#include <QPointer>
#include <QQueue>

// The app-wide "progress queue": jobs run one at a time on
// QThreadPool via FileOpTask, queued in submission order. A process-wide
// singleton rather than something threaded through FilePane/PaneContainer/
// PaneGridWidget constructors -- same pragmatic choice as
// QThreadPool::globalInstance(), which the rest of the codebase already
// relies on.
//
// This is also the single centralized read-only enforcement point for
// §10: submit() rejects (returns nullptr) a delete whose source pane is
// read-only, or a Move where either the source or destination pane is
// read-only, before the job ever reaches the queue. A Copy into a
// read-only pane is accepted, and FileOpTask then refuses to replace
// anything that already exists there.
class OpsEngine : public QObject
{
    Q_OBJECT

public:
    static OpsEngine &instance();

    // Returns nullptr if rejected outright (read-only violation), with
    // *rejectionReason set to a user-facing message. Otherwise returns a
    // handle scoped to this submission; it emits finished() and then
    // deletes itself shortly after. Cancel a job through its handle.
    FileOpHandle *submit(const FileOpRequest &request, QString *rejectionReason = nullptr);

    // Lists a job that runs outside the queue (an archive extraction or
    // creation, which has its own task) alongside the queued ones, so one
    // panel can show everything that is going on. The handle's own
    // finished() ends its entry.
    void announce(FileOpHandle *handle, const QString &title);

    // "Copy 3 items to D:\Backup" -- what a job is, for lists and titles.
    static QString describe(const FileOpRequest &request);

    // Cancels the running job and every waiting one (application exit).
    void cancelAll();

    // True while a job is running or waiting.
    bool isBusy() const { return m_busy; }

signals:
    void busyChanged(bool busy);
    // A job now exists (queued, or announced). pausable is false for
    // announced jobs.
    void jobAdded(FileOpHandle *handle, const QString &title, bool pausable);

private:
    OpsEngine() = default;

    struct QueuedJob
    {
        FileOpRequest request;
        QPointer<FileOpHandle> handle;
    };

    void startNext();

    QQueue<QueuedJob> m_queue;
    QPointer<FileOpHandle> m_current;
    bool m_busy = false;
};
