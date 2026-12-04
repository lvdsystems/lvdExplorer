#include "core/archive/archivereader.h"

#include "core/ops/fsutil.h"

#include <archive.h>
#include <archive_entry.h>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QSet>

namespace {

constexpr size_t kBlockSize = 10240;

struct ArchiveHandle
{
    archive *a = nullptr;

    ArchiveHandle()
        : a(archive_read_new())
    {
        archive_read_support_format_zip(a);
        archive_read_support_format_7zip(a);
        archive_read_support_format_rar(a);
        archive_read_support_format_rar5(a);
        archive_read_support_format_tar(a);
        archive_read_support_format_gnutar(a);
        // Decompression filters for the tar family (.tar.gz, .tar.xz, ...).
        archive_read_support_filter_gzip(a);
        archive_read_support_filter_bzip2(a);
        archive_read_support_filter_xz(a);
        archive_read_support_filter_zstd(a);
    }

    ~ArchiveHandle()
    {
        archive_read_free(a);
    }

    bool open(const QString &path, QString *error, const QString &password = {})
    {
        if (!password.isEmpty())
            archive_read_add_passphrase(a, password.toUtf8().constData());
#ifdef _WIN32
        const int status = archive_read_open_filename_w(a, reinterpret_cast<const wchar_t *>(path.utf16()), kBlockSize);
#else
        const int status = archive_read_open_filename(a, QFile::encodeName(path).constData(), kBlockSize);
#endif
        if (status != ARCHIVE_OK) {
            if (error)
                *error = QString::fromUtf8(archive_error_string(a));
            return false;
        }
        return true;
    }
};

// Entry names are normalized to '/'-separated and without a trailing slash;
// the caller decides whether a directory marker was present.
QString normalizedEntryPath(archive_entry *entry, bool *isDirMarker)
{
    const char *raw = archive_entry_pathname_utf8(entry);
    if (!raw)
        return {};

    QString path = QString::fromUtf8(raw).replace(QLatin1Char('\\'), QLatin1Char('/'));
    *isDirMarker = path.endsWith(QLatin1Char('/'));
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    while (path.startsWith(QLatin1String("./")))
        path.remove(0, 2);
    return path;
}

// Rejects absolute names and "..", so a crafted archive can't write outside
// the extraction folder ("zip slip").
bool isSafeRelativePath(const QString &path)
{
    if (path.isEmpty() || path.startsWith(QLatin1Char('/')) || path.contains(QLatin1Char(':')))
        return false;
    const QStringList parts = path.split(QLatin1Char('/'));
    for (const QString &part : parts) {
        if (part == QLatin1String("..") || part.isEmpty())
            return false;
    }
    return true;
}

bool matchesWanted(const QString &entryPath, const QStringList &wanted)
{
    for (const QString &want : wanted) {
        if (entryPath == want || entryPath.startsWith(want + QLatin1Char('/')))
            return true;
    }
    return false;
}

} // namespace

bool ArchiveReader::isArchiveFile(const QString &path)
{
    static const QStringList suffixes = {
        QStringLiteral(".zip"),     QStringLiteral(".7z"),      QStringLiteral(".rar"),  QStringLiteral(".tar"),
        QStringLiteral(".tar.gz"),  QStringLiteral(".tgz"),     QStringLiteral(".tar.bz2"), QStringLiteral(".tbz2"),
        QStringLiteral(".tar.xz"),  QStringLiteral(".txz"),     QStringLiteral(".tar.zst"),
    };
    const QString name = QFileInfo(path).fileName().toLower();
    for (const QString &suffix : suffixes) {
        if (name.endsWith(suffix) && name.size() > suffix.size())
            return true;
    }
    return false;
}

bool ArchiveReader::splitArchivePath(const QString &path, QString *archivePath, QString *innerPath)
{
    const QFileInfo direct(path);
    if (direct.isFile() && isArchiveFile(path)) {
        if (archivePath)
            *archivePath = path;
        if (innerPath)
            innerPath->clear();
        return true;
    }
    if (direct.exists())
        return false;

    QString current = path;
    QStringList trailing;
    while (true) {
        const QFileInfo info(current);
        const QString parent = info.absolutePath();
        if (parent == current || parent.isEmpty())
            return false;
        trailing.prepend(info.fileName());
        current = parent;
        const QFileInfo candidate(current);
        if (candidate.isFile() && isArchiveFile(current)) {
            if (archivePath)
                *archivePath = current;
            if (innerPath)
                *innerPath = trailing.join(QLatin1Char('/'));
            return true;
        }
        if (candidate.exists())
            return false;
    }
}

bool ArchiveReader::list(const QString &archivePath, QVector<ArchiveEntry> *entries, QString *error)
{
    entries->clear();
    ArchiveHandle handle;
    if (!handle.open(archivePath, error))
        return false;

    QSet<QString> seenDirs;
    while (true) {
        archive_entry *entry = nullptr;
        const int status = archive_read_next_header(handle.a, &entry);
        if (status == ARCHIVE_EOF)
            break;
        if (status < ARCHIVE_WARN) {
            if (error)
                *error = QString::fromUtf8(archive_error_string(handle.a));
            return false;
        }

        bool dirMarker = false;
        const QString path = normalizedEntryPath(entry, &dirMarker);
        if (path.isEmpty() || !isSafeRelativePath(path))
            continue;

        ArchiveEntry item;
        item.path = path;
        item.isDir = dirMarker || archive_entry_filetype(entry) == AE_IFDIR;
        item.size = item.isDir ? 0 : archive_entry_size(entry);
        if (archive_entry_mtime_is_set(entry))
            item.modified = QDateTime::fromSecsSinceEpoch(archive_entry_mtime(entry));
        entries->append(item);
        if (item.isDir)
            seenDirs.insert(path);
    }

    // Some archives omit explicit folder entries; synthesize them so every
    // file's parent can still be navigated into.
    const QVector<ArchiveEntry> explicitEntries = *entries;
    for (const ArchiveEntry &item : explicitEntries) {
        QString parent = item.path;
        while (true) {
            const int slash = parent.lastIndexOf(QLatin1Char('/'));
            if (slash < 0)
                break;
            parent.truncate(slash);
            if (seenDirs.contains(parent))
                continue;
            seenDirs.insert(parent);
            ArchiveEntry dir;
            dir.path = parent;
            dir.isDir = true;
            dir.modified = item.modified;
            entries->append(dir);
        }
    }
    return true;
}

bool ArchiveReader::hasEncryptedEntries(const QString &archivePath)
{
    ArchiveHandle handle;
    if (!handle.open(archivePath, nullptr))
        return false;
    while (true) {
        archive_entry *entry = nullptr;
        const int status = archive_read_next_header(handle.a, &entry);
        if (status == ARCHIVE_EOF)
            break;
        if (status < ARCHIVE_WARN)
            return archive_read_has_encrypted_entries(handle.a) == 1;
        if (archive_entry_is_data_encrypted(entry) > 0 || archive_entry_is_metadata_encrypted(entry) > 0)
            return true;
    }
    return false;
}

bool ArchiveReader::passwordWorks(const QString &archivePath, const QString &password)
{
    ArchiveHandle handle;
    if (!handle.open(archivePath, nullptr, password))
        return false;
    while (true) {
        archive_entry *entry = nullptr;
        const int status = archive_read_next_header(handle.a, &entry);
        if (status == ARCHIVE_EOF)
            return true; // nothing encrypted to disprove it
        if (status < ARCHIVE_WARN)
            return false;
        if (archive_entry_is_data_encrypted(entry) <= 0 || archive_entry_filetype(entry) != AE_IFREG)
            continue;
        // Read the entry through: the traditional ZIP cipher only checks
        // one byte of the password up front, the checksum at the end of the
        // entry is what really tells. Capped, so a huge first file doesn't
        // make the password prompt hang; extract() still reports a bad
        // password as an error if the short read was fooled.
        char buffer[64 * 1024];
        qint64 total = 0;
        while (total < 16 * 1024 * 1024) {
            const la_ssize_t read = archive_read_data(handle.a, buffer, sizeof buffer);
            if (read < 0)
                return false;
            if (read == 0)
                break;
            total += read;
        }
        return true;
    }
}

bool ArchiveReader::resolvePassword(const QString &archivePath, QString *password)
{
    password->clear();
    if (!hasEncryptedEntries(archivePath))
        return true;

    const QString name = QFileInfo(archivePath).fileName();
    bool wrong = false;
    while (true) {
        QString entered;
        bool accepted = false;
        // The prompt has to show on the GUI thread; this blocks the worker
        // until the user answers (same as the conflict prompts).
        QMetaObject::invokeMethod(
            qApp,
            [&] {
                const QString label = wrong
                    ? QCoreApplication::translate("ArchiveReader", "That password did not work. Password for “%1”:")
                    : QCoreApplication::translate("ArchiveReader", "“%1” is password-protected. Password:");
                entered = QInputDialog::getText(QApplication::activeWindow(),
                                                QCoreApplication::translate("ArchiveReader", "Archive Password"),
                                                label.arg(name), QLineEdit::Password, QString(), &accepted);
            },
            Qt::BlockingQueuedConnection);
        if (!accepted)
            return false;
        if (!entered.isEmpty() && passwordWorks(archivePath, entered)) {
            *password = entered;
            return true;
        }
        wrong = true;
    }
}

bool ArchiveReader::extract(const QString &archivePath, const QStringList &entryPaths, const QString &destDir,
                            QStringList *extractedFiles, QString *error, const ArchiveExtractOptions &options)
{
    extractedFiles->clear();
    if (entryPaths.isEmpty())
        return true;

    ArchiveHandle handle;
    if (!handle.open(archivePath, error, options.password))
        return false;

    const auto isCancelled = [&options] { return options.cancelled && options.cancelled->loadRelaxed() != 0; };

    const QDir destination(destDir);
    while (true) {
        if (isCancelled()) {
            if (error)
                error->clear();
            return false;
        }

        archive_entry *entry = nullptr;
        const int status = archive_read_next_header(handle.a, &entry);
        if (status == ARCHIVE_EOF)
            break;
        if (status < ARCHIVE_WARN) {
            if (error)
                *error = QString::fromUtf8(archive_error_string(handle.a));
            return false;
        }

        bool dirMarker = false;
        const QString path = normalizedEntryPath(entry, &dirMarker);
        if (path.isEmpty() || !isSafeRelativePath(path) || !matchesWanted(path, entryPaths))
            continue;
        if (dirMarker || archive_entry_filetype(entry) == AE_IFDIR) {
            destination.mkpath(path);
            continue;
        }
        // Links, devices and the like are not recreated: only real files.
        if (archive_entry_filetype(entry) != AE_IFREG)
            continue;

        QString outPath = destination.filePath(path);
        const QFileInfo existing(outPath);
        if (existing.exists()) {
            if (existing.isDir()) {
                if (error)
                    *error = QStringLiteral("%1 already exists as a folder").arg(QDir::toNativeSeparators(outPath));
                return false;
            }
            if (options.existing == ExistingFilePolicy::Skip) {
                archive_read_data_skip(handle.a);
                continue;
            }
            if (options.existing == ExistingFilePolicy::KeepBoth)
                outPath = FsUtil::uniqueNumberedPath(outPath);
        }

        QDir().mkpath(QFileInfo(outPath).absolutePath());
        const QString tempPath = FsUtil::temporarySiblingPath(outPath);
        QFile out(tempPath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (error)
                *error = QStringLiteral("Could not write %1: %2").arg(QDir::toNativeSeparators(outPath), out.errorString());
            return false;
        }

        QString failure;
        bool cancelled = false;
        char buffer[64 * 1024];
        while (true) {
            if (isCancelled()) {
                cancelled = true;
                break;
            }
            const la_ssize_t read = archive_read_data(handle.a, buffer, sizeof buffer);
            if (read == 0)
                break;
            if (read < 0) {
                failure = archive_entry_is_data_encrypted(entry) > 0
                    ? (options.password.isEmpty()
                           ? QStringLiteral("%1 is password-protected").arg(path)
                           : QStringLiteral("%1 could not be decrypted (wrong password?)").arg(path))
                    : QString::fromUtf8(archive_error_string(handle.a));
                break;
            }
            if (out.write(buffer, read) != read) {
                failure = QStringLiteral("Could not write %1: %2").arg(QDir::toNativeSeparators(outPath), out.errorString());
                break;
            }
            if (options.progress)
                options.progress(read, path);
        }
        if (failure.isEmpty() && !cancelled && !out.flush())
            failure = QStringLiteral("Could not write %1: %2").arg(QDir::toNativeSeparators(outPath), out.errorString());
        if (failure.isEmpty() && !cancelled && archive_entry_mtime_is_set(entry)) {
            out.setFileTime(QDateTime::fromSecsSinceEpoch(archive_entry_mtime(entry)),
                            QFileDevice::FileModificationTime);
        }
        out.close();

        if (failure.isEmpty() && !cancelled && !FsUtil::replaceWithBackup(outPath, tempPath))
            failure = QStringLiteral("Could not replace %1").arg(QDir::toNativeSeparators(outPath));

        if (cancelled || !failure.isEmpty()) {
            FsUtil::removeDebris(tempPath);
            if (error)
                *error = failure; // empty when cancelled
            return false;
        }
        extractedFiles->append(outPath);
    }
    return true;
}
