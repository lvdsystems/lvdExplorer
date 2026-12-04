#pragma once

#include <QAtomicInt>
#include <QObject>
#include <QSharedPointer>
#include <QStringList>

// Per-job handle: returned by OpsEngine::submit(), and also created
// directly by the archive extract/create tasks' callers. Exists so a caller
// can tell "did *my* job finish" apart from any other job, and cancel that
// job and no other. Deleted automatically shortly after finished() is
// emitted when it comes from OpsEngine.
class FileOpHandle : public QObject
{
    Q_OBJECT

public:
    explicit FileOpHandle(QObject *parent = nullptr)
        : QObject(parent)
        , m_cancelled(QSharedPointer<QAtomicInt>::create(0))
        , m_paused(QSharedPointer<QAtomicInt>::create(0))
    {
    }

    // Cancels this job only: a running one stops at its next check, a
    // queued one is dropped before it starts.
    void cancel() { m_cancelled->storeRelaxed(1); }
    bool isCancelled() const { return m_cancelled->loadRelaxed() != 0; }
    QSharedPointer<QAtomicInt> cancelFlag() const { return m_cancelled; }

    // A paused job holds where it is (between chunks of a file) until
    // resumed or cancelled. Only OpsEngine jobs honour this.
    void setPaused(bool paused)
    {
        if (isPaused() == paused)
            return;
        m_paused->storeRelaxed(paused ? 1 : 0);
        emit pausedChanged(paused);
    }
    bool isPaused() const { return m_paused->loadRelaxed() != 0; }
    QSharedPointer<QAtomicInt> pauseFlag() const { return m_paused; }

signals:
    void pausedChanged(bool paused);
    // The job left the queue and began running.
    void started();
    void progress(int itemsDone, int itemsTotal, const QString &currentItem);
    // bytesTotal is 0 when the job has no meaningful byte total (deletes,
    // same-volume moves); the item counts are the only progress then.
    void byteProgress(qint64 bytesDone, qint64 bytesTotal);
    // See FileOpTask::transferred(). Emitted before finished().
    void transferred(const QStringList &sourcePaths, const QStringList &destPaths);
    // failedItems: "name" or "name: reason", one per item that was not
    // fully processed. Items the user chose to skip are not failures.
    void finished(bool wasCancelled, const QStringList &failedItems);

private:
    QSharedPointer<QAtomicInt> m_cancelled;
    QSharedPointer<QAtomicInt> m_paused;
};
