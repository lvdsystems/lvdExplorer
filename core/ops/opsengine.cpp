#include "core/ops/opsengine.h"

#include "core/ops/fileoptask.h"

#include <QDir>
#include <QThreadPool>

OpsEngine &OpsEngine::instance()
{
    static OpsEngine engine;
    return engine;
}

FileOpHandle *OpsEngine::submit(const FileOpRequest &request, QString *rejectionReason)
{
    const bool isDelete = request.kind == FileOpKind::Delete || request.kind == FileOpKind::DeletePermanently;
    const bool blockedDelete = isDelete && request.sourceReadOnly;
    const bool blockedMove = request.kind == FileOpKind::Move && (request.sourceReadOnly || request.destReadOnly);

    if (blockedDelete || blockedMove) {
        if (rejectionReason) {
            *rejectionReason = blockedMove
                ? QObject::tr("Pane is read-only: move is blocked. Hold Ctrl to copy instead.")
                : QObject::tr("Pane is read-only: delete is blocked.");
        }
        return nullptr;
    }

    auto *handle = new FileOpHandle;
    m_queue.enqueue({request, handle});
    emit jobAdded(handle, describe(request), /*pausable=*/true);

    if (!m_busy)
        startNext();

    return handle;
}

void OpsEngine::announce(FileOpHandle *handle, const QString &title)
{
    if (handle)
        emit jobAdded(handle, title, /*pausable=*/false);
}

QString OpsEngine::describe(const FileOpRequest &request)
{
    const int count = request.sourcePaths.size();
    const QString dest = QDir::toNativeSeparators(request.destDir);
    switch (request.kind) {
    case FileOpKind::Copy:
        return tr("Copy %n item(s) to %1", nullptr, count).arg(dest);
    case FileOpKind::Move:
        return tr("Move %n item(s) to %1", nullptr, count).arg(dest);
    case FileOpKind::Delete:
        return tr("Move %n item(s) to the Trash", nullptr, count);
    case FileOpKind::DeletePermanently:
        return tr("Delete %n item(s) permanently", nullptr, count);
    }
    return {};
}

void OpsEngine::cancelAll()
{
    for (const QueuedJob &job : std::as_const(m_queue)) {
        if (job.handle)
            job.handle->cancel();
    }
    if (m_current)
        m_current->cancel();
}

void OpsEngine::startNext()
{
    while (!m_queue.isEmpty()) {
        QueuedJob job = m_queue.dequeue();
        QPointer<FileOpHandle> handle = job.handle;
        if (!handle)
            continue;

        if (!m_busy) {
            m_busy = true;
            emit busyChanged(true);
        }

        // A job cancelled while it was still waiting never starts. Reported
        // through the event loop, like a real job, so a caller that connects
        // to finished() right after submit() still hears about it.
        if (handle->isCancelled()) {
            QMetaObject::invokeMethod(this, [this, handle] {
                if (handle) {
                    emit handle->finished(true, {});
                    handle->deleteLater();
                }
                startNext();
            }, Qt::QueuedConnection);
            return;
        }

        m_current = handle;
        emit handle->started();
        auto *task = new FileOpTask(job.request, handle->cancelFlag(), handle->pauseFlag());
        connect(task, &FileOpTask::progress, this, [handle](int done, int total, const QString &item) {
            if (handle)
                emit handle->progress(done, total, item);
        });
        connect(task, &FileOpTask::byteProgress, this, [handle](qint64 done, qint64 total) {
            if (handle)
                emit handle->byteProgress(done, total);
        });
        connect(task, &FileOpTask::transferred, this, [handle](const QStringList &sources, const QStringList &dests) {
            if (handle)
                emit handle->transferred(sources, dests);
        });
        connect(task, &FileOpTask::finished, this, [this, handle](bool wasCancelled, const QStringList &failed) {
            if (handle) {
                emit handle->finished(wasCancelled, failed);
                handle->deleteLater();
            }
            startNext();
        });

        QThreadPool::globalInstance()->start(task);
        return;
    }

    if (m_busy) {
        m_busy = false;
        emit busyChanged(false);
    }
}
