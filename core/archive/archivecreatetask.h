#pragma once

#include "core/archive/archivewriter.h"

#include <QAtomicInt>
#include <QObject>
#include <QRunnable>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

// Builds a ZIP (or 7z) from sourcePaths in the background. Used by the
// "Create Zip..." context-menu action.
class ArchiveCreateTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    ArchiveCreateTask(QString archivePath, QStringList sourcePaths, QSharedPointer<QAtomicInt> cancelled = {},
                      ArchiveFormat format = ArchiveFormat::Zip, bool addToExisting = false);

    void run() override;

signals:
    void progress(int itemsDone, int itemsTotal, QString currentItem);
    void byteProgress(qint64 bytesDone, qint64 bytesTotal);
    // archivePath echoes the constructor argument; empty (with a non-empty
    // error) on failure, empty with an empty error when cancelled.
    void finished(QString archivePath, QString error);

private:
    QString m_archivePath;
    QStringList m_sourcePaths;
    QSharedPointer<QAtomicInt> m_cancelled;
    ArchiveFormat m_format;
    bool m_addToExisting;
};
