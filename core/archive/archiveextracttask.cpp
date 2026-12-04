#include "core/archive/archiveextracttask.h"

#include "core/archive/archivereader.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>

ArchiveExtractTask::ArchiveExtractTask(QString archivePath, QStringList entryPaths, QString destDir,
                                       QSharedPointer<QAtomicInt> cancelled)
    : m_archivePath(std::move(archivePath))
    , m_entryPaths(std::move(entryPaths))
    , m_destDir(std::move(destDir))
    , m_cancelled(cancelled ? std::move(cancelled) : QSharedPointer<QAtomicInt>::create(0))
{
    setAutoDelete(true);
}

void ArchiveExtractTask::run()
{
    QStringList extracted;
    QString error;
    ArchiveExtractOptions options;
    options.cancelled = m_cancelled.data();
    if (!ArchiveReader::resolvePassword(m_archivePath, &options.password)) {
        m_cancelled->storeRelaxed(1); // giving up at the prompt is a cancel, not an error
        emit finished({}, QString());
        return;
    }
    QElapsedTimer throttle;
    options.progress = [&](qint64, const QString &entryPath) {
        if (throttle.isValid() && throttle.elapsed() < 100)
            return;
        throttle.restart();
        emit progress(0, 0, entryPath.section(QLatin1Char('/'), -1));
    };
    const bool ok = ArchiveReader::extract(m_archivePath, m_entryPaths, m_destDir, &extracted, &error, options);

    QStringList topLevel;
    if (ok) {
        const QDir destination(m_destDir);
        for (const QString &entry : std::as_const(m_entryPaths)) {
            const QString path = destination.filePath(entry);
            if (QFileInfo::exists(path))
                topLevel.append(path);
        }
    }
    emit finished(topLevel, ok ? QString() : error);
}
