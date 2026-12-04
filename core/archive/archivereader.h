#pragma once

#include <QAtomicInt>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

struct ArchiveEntry
{
    QString path; // inside the archive, '/'-separated, no trailing slash
    bool isDir = false;
    qint64 size = 0;
    QDateTime modified;
};

// What extract() does when a file it is about to write already exists.
enum class ExistingFilePolicy { Overwrite, Skip, KeepBoth };

struct ArchiveExtractOptions
{
    ExistingFilePolicy existing = ExistingFilePolicy::Overwrite;
    const QAtomicInt *cancelled = nullptr;
    // For archives with encrypted entries (see resolvePassword()).
    QString password;
    // Called as data is written: bytes just written, and the entry's path.
    std::function<void(qint64 bytes, const QString &entryPath)> progress;
};

// Read-only access to ZIP, 7z, RAR and tar (plain or gzip/bzip2/xz/zstd
// compressed) archives through libarchive. Blocking: callers run these off
// the UI thread.
class ArchiveReader
{
public:
    static bool isArchiveFile(const QString &path);

    // A folder inside an archive is addressed as "<archive>/<inner>" -- the
    // same string a breadcrumb and session state can carry. Returns true
    // when path is (or lies within) an existing archive file.
    static bool splitArchivePath(const QString &path, QString *archivePath, QString *innerPath);

    static bool list(const QString &archivePath, QVector<ArchiveEntry> *entries, QString *error);

    // Password-protected archives. Supported where libarchive supports
    // them: ZIP (traditional and AES encryption). An encrypted 7z or RAR
    // is reported as an error by list()/extract().
    static bool hasEncryptedEntries(const QString &archivePath);
    // Reads the first encrypted entry with `password` to see if it opens.
    static bool passwordWorks(const QString &archivePath, const QString &password);
    // For worker threads, before extracting: if the archive is encrypted,
    // asks for its password on the GUI thread until one works. Returns
    // false if the user gave up; *password stays empty for an archive that
    // needs none.
    static bool resolvePassword(const QString &archivePath, QString *password);

    // Extracts each requested entry, plus everything beneath it when it's a
    // directory, into destDir keeping the archive-relative layout.
    // Every file is written to a scratch path next to its destination and
    // only moved into place once complete, so an existing file is never
    // left truncated by a failed, cancelled or out-of-space extraction.
    // Returns false with an empty *error when cancelled.
    static bool extract(const QString &archivePath, const QStringList &entryPaths, const QString &destDir,
                        QStringList *extractedFiles, QString *error, const ArchiveExtractOptions &options = {});
};
