#pragma once

#include <QAtomicInt>
#include <QObject>
#include <QRunnable>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

// Files with identical content: same size and same SHA-256.
struct DuplicateGroup
{
    qint64 size = 0;
    QStringList paths; // two or more, sorted

    // What deleting all but one copy would free.
    qint64 wastedBytes() const { return size * (paths.size() - 1); }
};

// Finds groups of identical files under root. Three passes, each only on
// what survived the one before, so most files are never read at all: group
// by size, then by a hash of the first 64 KiB, then by a hash of the whole
// file.
//
// Left out on purpose: empty files (all "identical", none worth listing),
// symbolic links (a link and its target are not two copies -- deleting the
// "duplicate" target would break the link), and anything behind a directory
// link. Hidden files are included.
//
// progress(filesRead, filesToRead) covers the two hashing passes. Returns
// an empty list if cancelled. Largest waste first.
QVector<DuplicateGroup> findDuplicates(const QString &root, bool recursive, const QAtomicInt *cancelled = nullptr,
                                       const std::function<void(int done, int total)> &progress = {});

class DuplicateFinderTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    DuplicateFinderTask(QString root, bool recursive, QSharedPointer<QAtomicInt> cancelled);

    void run() override;

signals:
    void progress(int done, int total);
    void finished(QVector<DuplicateGroup> groups, bool wasCancelled);

private:
    QString m_root;
    bool m_recursive;
    QSharedPointer<QAtomicInt> m_cancelled;
};
