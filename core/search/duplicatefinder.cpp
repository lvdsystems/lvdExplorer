#include "core/search/duplicatefinder.h"

#include "core/ops/fsutil.h"

#include <QCryptographicHash>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>

namespace {

constexpr qint64 kHeadBytes = 64 * 1024;

bool isCancelled(const QAtomicInt *cancelled)
{
    return cancelled && cancelled->loadRelaxed() != 0;
}

bool collect(const QString &folder, bool recursive, const QAtomicInt *cancelled, QHash<qint64, QStringList> *bySize)
{
    // No QDirIterator::Subdirectories: it would descend into junctions.
    QDirIterator it(folder, FsUtil::kAllEntries);
    while (it.hasNext()) {
        if (isCancelled(cancelled))
            return false;
        it.next();
        const QFileInfo info = it.fileInfo();
        if (info.isSymbolicLink() || FsUtil::isDirectoryLink(info))
            continue;
        if (info.isDir()) {
            if (recursive && !collect(info.filePath(), recursive, cancelled, bySize))
                return false;
            continue;
        }
        if (info.isFile() && info.size() > 0)
            (*bySize)[info.size()].append(info.filePath());
    }
    return true;
}

// Hash of the first `limit` bytes (the whole file when limit < 0). Empty on
// a read error or cancel: such a file simply joins no group.
QByteArray hashFile(const QString &path, qint64 limit, const QAtomicInt *cancelled)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray buffer(1 << 20, Qt::Uninitialized);
    qint64 remaining = limit;
    for (;;) {
        if (isCancelled(cancelled))
            return {};
        const qint64 want = limit < 0 ? buffer.size() : qMin<qint64>(buffer.size(), remaining);
        if (want == 0)
            break;
        const qint64 got = file.read(buffer.data(), want);
        if (got < 0)
            return {};
        if (got == 0)
            break;
        hash.addData(QByteArrayView(buffer.constData(), got));
        if (limit >= 0)
            remaining -= got;
    }
    return hash.result();
}

} // namespace

QVector<DuplicateGroup> findDuplicates(const QString &root, bool recursive, const QAtomicInt *cancelled,
                                       const std::function<void(int done, int total)> &progress)
{
    QHash<qint64, QStringList> bySize;
    if (!collect(root, recursive, cancelled, &bySize))
        return {};

    int total = 0;
    for (auto it = bySize.constBegin(); it != bySize.constEnd(); ++it) {
        if (it.value().size() > 1)
            total += it.value().size();
    }

    int done = 0;
    QElapsedTimer throttle;
    throttle.start();
    auto report = [&](bool force) {
        if (progress && (force || throttle.elapsed() >= 100)) {
            throttle.restart();
            progress(done, total);
        }
    };
    report(true);

    QVector<DuplicateGroup> groups;
    for (auto it = bySize.constBegin(); it != bySize.constEnd(); ++it) {
        if (it.value().size() < 2)
            continue;
        const qint64 size = it.key();

        QHash<QByteArray, QStringList> byHead;
        for (const QString &path : it.value()) {
            const QByteArray head = hashFile(path, kHeadBytes, cancelled);
            if (isCancelled(cancelled))
                return {};
            ++done;
            report(false);
            if (!head.isEmpty())
                byHead[head].append(path);
        }

        for (auto headIt = byHead.constBegin(); headIt != byHead.constEnd(); ++headIt) {
            if (headIt.value().size() < 2)
                continue;

            QHash<QByteArray, QStringList> byContent;
            if (size <= kHeadBytes) {
                byContent.insert(headIt.key(), headIt.value()); // the head was the whole file
            } else {
                for (const QString &path : headIt.value()) {
                    const QByteArray full = hashFile(path, -1, cancelled);
                    if (isCancelled(cancelled))
                        return {};
                    if (!full.isEmpty())
                        byContent[full].append(path);
                }
            }

            for (auto contentIt = byContent.constBegin(); contentIt != byContent.constEnd(); ++contentIt) {
                if (contentIt.value().size() < 2)
                    continue;
                DuplicateGroup group;
                group.size = size;
                group.paths = contentIt.value();
                group.paths.sort(Qt::CaseInsensitive);
                groups.append(group);
            }
        }
    }
    report(true);

    std::sort(groups.begin(), groups.end(), [](const DuplicateGroup &a, const DuplicateGroup &b) {
        if (a.wastedBytes() != b.wastedBytes())
            return a.wastedBytes() > b.wastedBytes();
        return a.paths.first() < b.paths.first();
    });
    return groups;
}

DuplicateFinderTask::DuplicateFinderTask(QString root, bool recursive, QSharedPointer<QAtomicInt> cancelled)
    : m_root(std::move(root))
    , m_recursive(recursive)
    , m_cancelled(std::move(cancelled))
{
    setAutoDelete(true);
}

void DuplicateFinderTask::run()
{
    const QVector<DuplicateGroup> groups = findDuplicates(
        m_root, m_recursive, m_cancelled.data(), [this](int done, int total) { emit progress(done, total); });
    emit finished(groups, m_cancelled && m_cancelled->loadRelaxed() != 0);
}
