#include "core/ops/foldercompare.h"

#include "core/ops/fsutil.h"

#include <QDir>
#include <QFileInfo>
#include <QMap>

namespace {

bool isCancelled(const QAtomicInt *cancelled)
{
    return cancelled && cancelled->loadRelaxed() != 0;
}

// A directory link counts as a plain entry, never as a folder to descend
// into: following it could loop, and would compare content that lives
// somewhere else entirely.
bool isRealDir(const QFileInfo &info)
{
    return info.isDir() && !FsUtil::isDirectoryLink(info);
}

struct Side
{
    QFileInfo a;
    QFileInfo b;
    bool inA = false;
    bool inB = false;
};

bool compareInto(const QString &folderA, const QString &folderB, const QString &prefix,
                 const FolderCompareOptions &options, const QAtomicInt *cancelled,
                 QVector<FolderCompareEntry> *result)
{
    // Keyed by the name as the platform compares names, so "Readme.txt"
    // and "README.TXT" pair up on Windows and stay apart on Linux.
    QMap<QString, Side> byName;
    auto key = [](const QString &name) {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        return name.toLower();
#else
        return name;
#endif
    };

    const QFileInfoList listA = QDir(folderA).entryInfoList(FsUtil::kAllEntries);
    for (const QFileInfo &info : listA) {
        Side &side = byName[key(info.fileName())];
        side.a = info;
        side.inA = true;
    }
    const QFileInfoList listB = QDir(folderB).entryInfoList(FsUtil::kAllEntries);
    for (const QFileInfo &info : listB) {
        Side &side = byName[key(info.fileName())];
        side.b = info;
        side.inB = true;
    }

    for (auto it = byName.constBegin(); it != byName.constEnd(); ++it) {
        if (isCancelled(cancelled))
            return false;
        const Side &side = it.value();
        const bool dirA = side.inA && isRealDir(side.a);
        const bool dirB = side.inB && isRealDir(side.b);

        if (options.recursive && dirA && dirB) {
            if (!compareInto(side.a.filePath(), side.b.filePath(), prefix + side.a.fileName() + QLatin1Char('/'),
                             options, cancelled, result)) {
                return false;
            }
            continue;
        }

        FolderCompareEntry entry;
        entry.name = prefix + (side.inA ? side.a.fileName() : side.b.fileName());
        entry.inA = side.inA;
        entry.inB = side.inB;
        entry.isDir = dirA || dirB;
        entry.typeMismatch = side.inA && side.inB && dirA != dirB;
        if (side.inA) {
            entry.sizeA = dirA ? -1 : side.a.size();
            entry.modifiedA = side.a.lastModified();
        }
        if (side.inB) {
            entry.sizeB = dirB ? -1 : side.b.size();
            entry.modifiedB = side.b.lastModified();
        }
        if (options.compareContents && side.inA && side.inB && !dirA && !dirB && entry.sizeA == entry.sizeB) {
            const bool same = FsUtil::sameContent(side.a.filePath(), side.b.filePath(), cancelled);
            if (isCancelled(cancelled))
                return false;
            entry.contentChecked = true;
            entry.contentDiffers = !same;
        }
        result->append(entry);
    }
    return true;
}

} // namespace

QVector<FolderCompareEntry> compareFolders(const QString &folderA, const QString &folderB,
                                           const FolderCompareOptions &options, const QAtomicInt *cancelled)
{
    QVector<FolderCompareEntry> result;
    compareInto(folderA, folderB, QString(), options, cancelled, &result);

    std::sort(result.begin(), result.end(), [](const FolderCompareEntry &a, const FolderCompareEntry &b) {
        return QString::compare(a.name, b.name, Qt::CaseInsensitive) < 0;
    });
    return result;
}

FolderCompareTask::FolderCompareTask(QString folderA, QString folderB, FolderCompareOptions options,
                                     QSharedPointer<QAtomicInt> cancelled)
    : m_folderA(std::move(folderA))
    , m_folderB(std::move(folderB))
    , m_options(options)
    , m_cancelled(std::move(cancelled))
{
    setAutoDelete(true);
}

void FolderCompareTask::run()
{
    const QVector<FolderCompareEntry> entries = compareFolders(m_folderA, m_folderB, m_options, m_cancelled.data());
    emit finished(entries, m_cancelled && m_cancelled->loadRelaxed() != 0);
}
