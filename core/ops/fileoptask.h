#pragma once

#include "core/ops/fileoprequest.h"

#include <QAtomicInt>
#include <QElapsedTimer>
#include <QObject>
#include <QRunnable>
#include <QSharedPointer>
#include <QStringList>
#include <QVector>

#include <optional>

// Executes one FileOpRequest off the UI thread.
//
// Safety rules this class exists to enforce:
//  - every recursive walk includes hidden and system entries;
//  - an existing destination is never removed before its replacement is
//    complete (see FsUtil::replaceWithBackup());
//  - a folder that already exists at the destination is merged into, never
//    replaced; a file/folder type mismatch fails instead of deleting either;
//  - the source of a Move is only deleted after the copy has been verified
//    (same file count and byte total), and never for a partial copy;
//  - a folder is never copied or moved into itself;
//  - directory links (symlinks, junctions) are never followed.
//
// A failure inside a tree does not stop the rest of that tree: everything
// that can be processed is, and the top-level item is reported as failed
// with the first reason.
class FileOpTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    FileOpTask(FileOpRequest request, QSharedPointer<QAtomicInt> cancelled, QSharedPointer<QAtomicInt> paused = {});

    void run() override;

    // What the user answered to a conflict prompt. Public for the prompt
    // helper in the .cpp.
    enum class ConflictChoice { Overwrite, Skip, KeepBoth, Cancel };
    struct ConflictAnswer
    {
        ConflictChoice choice = ConflictChoice::Cancel;
        bool applyToAll = false;
    };

signals:
    void progress(int itemsDone, int itemsTotal, QString currentItem);
    void byteProgress(qint64 bytesDone, qint64 bytesTotal);
    // Emitted just before finished(): the top-level items that went
    // through to a destination that did not exist before (index-matched
    // lists), i.e. the ones that can be undone by moving or removing the
    // destination without touching anything that was there already.
    void transferred(QStringList sourcePaths, QStringList destPaths);
    void finished(bool wasCancelled, QStringList failedItems);

private:
    enum class Outcome { Done, Skipped, Failed, Cancelled };

    bool cancelled() const { return m_cancelled->loadRelaxed() != 0; }
    bool isMove() const { return m_request.kind == FileOpKind::Move; }
    // Blocks while the job is paused; returns at once when cancelled.
    void waitWhilePaused() const;

    Outcome transfer(const QString &sourcePath, const QString &destPath, bool topLevel);
    Outcome transferFile(const QString &sourcePath, const QString &destPath, bool overwrite);
    Outcome transferDirectory(const QString &sourcePath, const QString &destPath);
    Outcome transferLink(const QString &sourcePath, const QString &destPath);
    Outcome moveFreshDirectoryByCopy(const QString &sourcePath, const QString &destPath);
    Outcome copyTree(const QString &sourcePath, const QString &destPath);
    bool copyOneFile(const QString &sourcePath, const QString &destPath);

    ConflictChoice resolveConflict(const QString &sourcePath, const QString &destPath, bool folders);
    Outcome fail(const QString &reason);
    void noteCurrentItem(const QString &name);
    void addBytes(qint64 bytes);
    void emitByteProgress(bool force);

    FileOpRequest m_request;
    QSharedPointer<QAtomicInt> m_cancelled;
    QSharedPointer<QAtomicInt> m_paused;

    // One "apply to all" answer per conflict kind settles every later
    // conflict of that kind in this operation.
    std::optional<ConflictChoice> m_fileConflictForAll;
    std::optional<ConflictChoice> m_folderConflictForAll;

    QString m_failureReason; // first reason for the current top-level item
    QString m_topLevelDest;  // where the current top-level item actually went
    bool m_topLevelFresh = false; // ...and whether nothing was there before
    int m_itemsDone = 0;
    int m_itemsTotal = 0;
    qint64 m_bytesDone = 0;
    qint64 m_bytesTotal = 0;
    QElapsedTimer m_progressThrottle;
};
