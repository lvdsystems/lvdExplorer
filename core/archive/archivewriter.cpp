#include "core/archive/archivewriter.h"

#include "core/ops/fsutil.h"

#include <archive.h>
#include <archive_entry.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace {

struct WriteContext
{
    archive *a = nullptr;
    const ArchiveWriteOptions *options = nullptr;
    QStringList excluded; // absolute paths that must never be added
    QString *error = nullptr;
    bool cancelled = false;

    bool isCancelled()
    {
        if (options->cancelled && options->cancelled->loadRelaxed() != 0)
            cancelled = true;
        return cancelled;
    }

    bool isExcluded(const QString &diskPath) const
    {
        const QString absolute = QDir::cleanPath(QFileInfo(diskPath).absoluteFilePath());
        for (const QString &path : excluded) {
            if (FsUtil::sameFileName(absolute, path))
                return true;
        }
        return false;
    }

    void setError(const QString &message)
    {
        if (error)
            *error = message;
    }
};

bool writeFileEntry(WriteContext &ctx, const QString &diskPath, const QString &entryName)
{
    QFile file(diskPath);
    if (!file.open(QIODevice::ReadOnly)) {
        ctx.setError(QStringLiteral("Could not read %1: %2").arg(QDir::toNativeSeparators(diskPath), file.errorString()));
        return false;
    }

    archive_entry *entry = archive_entry_new();
    archive_entry_set_pathname_utf8(entry, entryName.toUtf8().constData());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, file.size());
    archive_entry_set_mtime(entry, QFileInfo(diskPath).lastModified().toSecsSinceEpoch(), 0);
    const bool headerOk = archive_write_header(ctx.a, entry) == ARCHIVE_OK;
    archive_entry_free(entry);
    if (!headerOk) {
        ctx.setError(QString::fromUtf8(archive_error_string(ctx.a)));
        return false;
    }

    const QString fileName = QFileInfo(diskPath).fileName();
    char buffer[64 * 1024];
    while (true) {
        if (ctx.isCancelled())
            return false;
        const qint64 read = file.read(buffer, sizeof buffer);
        if (read < 0) {
            ctx.setError(QStringLiteral("Could not read %1: %2").arg(QDir::toNativeSeparators(diskPath), file.errorString()));
            return false;
        }
        if (read == 0)
            break;
        if (archive_write_data(ctx.a, buffer, static_cast<size_t>(read)) < 0) {
            ctx.setError(QString::fromUtf8(archive_error_string(ctx.a)));
            return false;
        }
        if (ctx.options->progress)
            ctx.options->progress(read, fileName);
    }
    return true;
}

bool writeDirEntry(WriteContext &ctx, const QString &entryName, const QDateTime &modified)
{
    archive_entry *entry = archive_entry_new();
    // A trailing slash marks a directory entry, the same convention
    // ArchiveReader::normalizedEntryPath() reads back on the way in.
    archive_entry_set_pathname_utf8(entry, (entryName + QLatin1Char('/')).toUtf8().constData());
    archive_entry_set_filetype(entry, AE_IFDIR);
    archive_entry_set_perm(entry, 0755);
    archive_entry_set_mtime(entry, modified.toSecsSinceEpoch(), 0);
    const bool ok = archive_write_header(ctx.a, entry) == ARCHIVE_OK;
    if (!ok)
        ctx.setError(QString::fromUtf8(archive_error_string(ctx.a)));
    archive_entry_free(entry);
    return ok;
}

// Recursively writes diskPath (a file or a folder) into the archive under
// entryName, the archive-relative path it should appear at.
bool addPath(WriteContext &ctx, const QString &diskPath, const QString &entryName)
{
    if (ctx.isCancelled())
        return false;
    if (ctx.isExcluded(diskPath))
        return true;

    const QFileInfo info(diskPath);
    if (!info.exists()) {
        ctx.setError(QStringLiteral("Could not read %1").arg(QDir::toNativeSeparators(diskPath)));
        return false;
    }
    if (FsUtil::isDirectoryLink(info))
        return true; // never followed: it could loop, or pull in an unrelated tree
    if (!info.isDir())
        return writeFileEntry(ctx, diskPath, entryName);

    if (!writeDirEntry(ctx, entryName, info.lastModified()))
        return false;

    const QDir dir(diskPath);
    const QStringList children = dir.entryList(FsUtil::kAllEntries);
    for (const QString &child : children) {
        if (!addPath(ctx, dir.filePath(child), entryName + QLatin1Char('/') + child))
            return false;
    }
    return true;
}

// Copies every entry of the existing archive into the one being written,
// except those under a top-level name that is about to be added anew.
bool copyExistingEntries(WriteContext &ctx, const QString &archivePath, const QStringList &replacedTopLevel)
{
    archive *in = archive_read_new();
    archive_read_support_format_zip(in);
    archive_read_support_format_7zip(in);
#ifdef _WIN32
    const int status = archive_read_open_filename_w(in, reinterpret_cast<const wchar_t *>(archivePath.utf16()), 10240);
#else
    const int status = archive_read_open_filename(in, QFile::encodeName(archivePath).constData(), 10240);
#endif
    bool ok = status == ARCHIVE_OK;
    if (!ok)
        ctx.setError(QStringLiteral("Could not read the existing archive: %1").arg(QString::fromUtf8(archive_error_string(in))));

    char buffer[64 * 1024];
    while (ok) {
        if (ctx.isCancelled()) {
            ok = false;
            break;
        }
        archive_entry *source = nullptr;
        const int next = archive_read_next_header(in, &source);
        if (next == ARCHIVE_EOF)
            break;
        if (next < ARCHIVE_WARN) {
            ctx.setError(QStringLiteral("Could not read the existing archive: %1")
                             .arg(QString::fromUtf8(archive_error_string(in))));
            ok = false;
            break;
        }

        const char *raw = archive_entry_pathname_utf8(source);
        QString path = raw ? QString::fromUtf8(raw) : QString::fromWCharArray(archive_entry_pathname_w(source));
        path.replace(QLatin1Char('\\'), QLatin1Char('/'));
        const bool isDir = path.endsWith(QLatin1Char('/')) || archive_entry_filetype(source) == AE_IFDIR;
        while (path.endsWith(QLatin1Char('/')))
            path.chop(1);
        if (path.isEmpty())
            continue;

        bool replaced = false;
        const QString top = path.section(QLatin1Char('/'), 0, 0);
        for (const QString &name : replacedTopLevel)
            replaced = replaced || FsUtil::sameFileName(name, top);
        if (replaced)
            continue; // its data is skipped by the next header read

        // Anything that can't be carried over faithfully stops the whole
        // operation: quietly dropping part of an archive while "adding" to
        // it would be data loss.
        if (archive_entry_is_data_encrypted(source) > 0) {
            ctx.setError(QStringLiteral("The existing archive has password-protected entries, which cannot be added to"));
            ok = false;
            break;
        }
        if (!isDir && archive_entry_filetype(source) != AE_IFREG) {
            ctx.setError(QStringLiteral("The existing archive contains links or special files, which cannot be added to"));
            ok = false;
            break;
        }

        archive_entry *entry = archive_entry_new();
        archive_entry_set_pathname_utf8(entry, (isDir ? path + QLatin1Char('/') : path).toUtf8().constData());
        archive_entry_set_filetype(entry, isDir ? AE_IFDIR : AE_IFREG);
        archive_entry_set_perm(entry, isDir ? 0755 : 0644);
        if (!isDir && archive_entry_size_is_set(source))
            archive_entry_set_size(entry, archive_entry_size(source));
        if (archive_entry_mtime_is_set(source))
            archive_entry_set_mtime(entry, archive_entry_mtime(source), 0);
        const bool headerOk = archive_write_header(ctx.a, entry) == ARCHIVE_OK;
        archive_entry_free(entry);
        if (!headerOk) {
            ctx.setError(QString::fromUtf8(archive_error_string(ctx.a)));
            ok = false;
            break;
        }
        if (isDir)
            continue;

        const QString fileName = path.section(QLatin1Char('/'), -1);
        while (true) {
            if (ctx.isCancelled()) {
                ok = false;
                break;
            }
            const la_ssize_t read = archive_read_data(in, buffer, sizeof buffer);
            if (read == 0)
                break;
            if (read < 0) {
                ctx.setError(QStringLiteral("Could not read the existing archive: %1")
                                 .arg(QString::fromUtf8(archive_error_string(in))));
                ok = false;
                break;
            }
            if (archive_write_data(ctx.a, buffer, static_cast<size_t>(read)) < 0) {
                ctx.setError(QString::fromUtf8(archive_error_string(ctx.a)));
                ok = false;
                break;
            }
            if (ctx.options->progress)
                ctx.options->progress(0, fileName); // label only: these bytes are not part of the sources' total
        }
    }
    archive_read_free(in);
    return ok;
}

} // namespace

bool ArchiveWriter::create(const QString &archivePath, const QStringList &sourcePaths, QString *error,
                           const ArchiveWriteOptions &options)
{
    if (error)
        error->clear();

    const QString tempPath = FsUtil::temporarySiblingPath(archivePath);

    archive *a = archive_write_new();
    if (options.format == ArchiveFormat::SevenZip)
        archive_write_set_format_7zip(a);
    else
        archive_write_set_format_zip(a);

#ifdef _WIN32
    const int status = archive_write_open_filename_w(a, reinterpret_cast<const wchar_t *>(tempPath.utf16()));
#else
    const int status = archive_write_open_filename(a, QFile::encodeName(tempPath).constData());
#endif
    if (status != ARCHIVE_OK) {
        if (error)
            *error = QString::fromUtf8(archive_error_string(a));
        archive_write_free(a);
        return false;
    }

    WriteContext ctx;
    ctx.a = a;
    ctx.options = &options;
    ctx.error = error;
    ctx.excluded = {QDir::cleanPath(QFileInfo(archivePath).absoluteFilePath()),
                    QDir::cleanPath(QFileInfo(tempPath).absoluteFilePath())};

    bool ok = true;
    if (options.addToExisting && QFileInfo(archivePath).isFile()) {
        QStringList replaced;
        for (const QString &sourcePath : sourcePaths)
            replaced.append(QFileInfo(sourcePath).fileName());
        ok = copyExistingEntries(ctx, archivePath, replaced);
    }
    for (const QString &sourcePath : sourcePaths) {
        if (!ok)
            break;
        if (!addPath(ctx, sourcePath, QFileInfo(sourcePath).fileName())) {
            ok = false;
            break;
        }
    }

    // The close is where buffered data and the central directory actually
    // hit the disk -- a full disk shows up here, not earlier.
    if (archive_write_close(a) != ARCHIVE_OK && ok) {
        ok = false;
        ctx.setError(QString::fromUtf8(archive_error_string(a)));
    }
    archive_write_free(a);

    if (ok && !FsUtil::replaceWithBackup(archivePath, tempPath)) {
        ok = false;
        ctx.setError(QStringLiteral("Could not replace %1").arg(QDir::toNativeSeparators(archivePath)));
    }
    if (!ok) {
        FsUtil::removeDebris(tempPath);
        if (ctx.cancelled && error)
            error->clear();
    }
    return ok;
}
