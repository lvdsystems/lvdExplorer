#pragma once

#include <QAtomicInt>
#include <QObject>
#include <QRunnable>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

// Lists an archive's top-level entries and extracts all of them into
// destDir, in one background task. Used by the "Extract Here"/"Extract to
// <folder>" context-menu actions, where -- unlike copying a selection
// already browsed inside the archive -- the caller doesn't know in advance
// which entries exist.
//
// Files that already exist in destDir are never overwritten silently: with
// askOnConflict the user is asked once, on the GUI thread, what to do with
// all of them (overwrite / skip / keep both / cancel); without it they are
// skipped.
class ArchiveExtractAllTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    ArchiveExtractAllTask(QString archivePath, QString destDir, QSharedPointer<QAtomicInt> cancelled = {},
                          bool askOnConflict = false);

    void run() override;

signals:
    void progress(int itemsDone, int itemsTotal, QString currentItem);
    void byteProgress(qint64 bytesDone, qint64 bytesTotal);
    // extractedTopLevelPaths is empty (with a non-empty error) on failure,
    // and empty with an empty error when cancelled.
    void finished(QStringList extractedTopLevelPaths, QString error);

private:
    QString m_archivePath;
    QString m_destDir;
    QSharedPointer<QAtomicInt> m_cancelled;
    bool m_askOnConflict;
};
