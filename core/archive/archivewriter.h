#pragma once

#include <QAtomicInt>
#include <QString>
#include <QStringList>

#include <functional>

enum class ArchiveFormat { Zip, SevenZip };

struct ArchiveWriteOptions
{
    ArchiveFormat format = ArchiveFormat::Zip;
    // If archivePath already exists, keep what it contains and add the
    // sources to it, instead of replacing it. An existing top-level entry
    // with the same name as a source is replaced by that source. The
    // archive is still rebuilt at a scratch path and swapped in, so a
    // failure leaves the existing archive exactly as it was.
    bool addToExisting = false;
    const QAtomicInt *cancelled = nullptr;
    // Called as data is read from disk: bytes just added, and the file's name.
    std::function<void(qint64 bytes, const QString &fileName)> progress;
};

// Write-only counterpart to ArchiveReader: builds a ZIP or 7z from real
// files and folders already on disk. Blocking: callers run this off the UI
// thread (see ArchiveCreateTask).
class ArchiveWriter
{
public:
    // Creates an archive at archivePath containing each of sourcePaths as a
    // top-level entry. A file becomes one entry; a folder is recursed into
    // (hidden files included, directory links not followed) and keeps its
    // own name as the prefix for everything nested under it.
    //
    // The archive is built at a scratch path next to archivePath and only
    // swapped in once complete: an existing archivePath is replaced on
    // success and left untouched on failure or cancel. archivePath itself
    // is never added to the archive, even if it sits inside a source.
    // Returns false with an empty *error when cancelled.
    static bool create(const QString &archivePath, const QStringList &sourcePaths, QString *error,
                       const ArchiveWriteOptions &options = {});

    static bool createZip(const QString &zipPath, const QStringList &sourcePaths, QString *error)
    {
        return create(zipPath, sourcePaths, error);
    }
};
