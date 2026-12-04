#include "core/archive/archivecreatetask.h"

#include "core/ops/fsutil.h"

#include <QElapsedTimer>

ArchiveCreateTask::ArchiveCreateTask(QString archivePath, QStringList sourcePaths,
                                     QSharedPointer<QAtomicInt> cancelled, ArchiveFormat format,
                                     bool addToExisting)
    : m_archivePath(std::move(archivePath))
    , m_sourcePaths(std::move(sourcePaths))
    , m_cancelled(cancelled ? std::move(cancelled) : QSharedPointer<QAtomicInt>::create(0))
    , m_format(format)
    , m_addToExisting(addToExisting)
{
    setAutoDelete(true);
}

void ArchiveCreateTask::run()
{
    FsUtil::TreeStats stats;
    for (const QString &sourcePath : std::as_const(m_sourcePaths)) {
        if (!FsUtil::measureTree(sourcePath, &stats, m_cancelled.data())) {
            emit finished(QString(), QString());
            return;
        }
    }

    ArchiveWriteOptions options;
    options.format = m_format;
    options.addToExisting = m_addToExisting;
    options.cancelled = m_cancelled.data();
    qint64 bytesDone = 0;
    QElapsedTimer throttle;
    options.progress = [&](qint64 bytes, const QString &fileName) {
        bytesDone += bytes;
        if (throttle.isValid() && throttle.elapsed() < 100)
            return;
        throttle.restart();
        emit progress(0, static_cast<int>(stats.files), fileName);
        emit byteProgress(bytesDone, stats.bytes);
    };

    QString error;
    if (!ArchiveWriter::create(m_archivePath, m_sourcePaths, &error, options)) {
        emit finished(QString(), error);
        return;
    }
    emit finished(m_archivePath, QString());
}
