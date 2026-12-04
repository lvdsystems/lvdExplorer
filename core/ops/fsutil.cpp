#include "core/ops/fsutil.h"

#include <QCoreApplication>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#include <cstring>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace FsUtil {

QString temporarySiblingPath(const QString &path)
{
    QString candidate = path + QStringLiteral(".lvdexplorer-tmp");
    int n = 0;
    while (QFileInfo::exists(candidate) || QFileInfo(candidate).isSymLink())
        candidate = path + QStringLiteral(".lvdexplorer-tmp%1").arg(++n);
    return candidate;
}

QString uniqueNumberedPath(const QString &path)
{
    const QFileInfo info(path);
    const QDir dir = info.absoluteDir();
    const QString suffix = info.isDir() ? QString() : info.suffix();
    const QString baseName = suffix.isEmpty() ? info.fileName() : info.completeBaseName();

    int n = 1;
    QString candidate;
    do {
        const QString numberedBase = QStringLiteral("%1 (%2)").arg(baseName).arg(n++);
        candidate = suffix.isEmpty() ? dir.filePath(numberedBase) : dir.filePath(numberedBase + QLatin1Char('.') + suffix);
    } while (QFileInfo::exists(candidate));
    return candidate;
}

bool removeFile(const QString &path)
{
    if (QFile::remove(path))
        return true;
    // Windows copies inherit the source's read-only attribute, and removing
    // a read-only file fails.
    QFile::setPermissions(path, QFile::permissions(path) | QFile::WriteOwner | QFile::WriteUser);
    return QFile::remove(path);
}

bool removeTree(const QString &path)
{
    const QFileInfo info(path);
    if (isDirectoryLink(info)) {
#ifdef Q_OS_WIN
        return QDir().rmdir(path); // removes the junction/link, not its target
#else
        return QFile::remove(path);
#endif
    }
    if (!info.isDir())
        return removeFile(path);

    bool ok = true;
    const QStringList children = QDir(path).entryList(kAllEntries);
    for (const QString &child : children)
        ok = removeTree(path + QLatin1Char('/') + child) && ok;
    return QDir().rmdir(path) && ok;
}

void removeDebris(const QString &path)
{
    const QFileInfo info(path);
    if (info.exists() || info.isSymLink())
        removeTree(path);
}

bool copyLink(const QString &sourcePath, const QString &destPath)
{
#ifdef Q_OS_WIN
    Q_UNUSED(sourcePath);
    Q_UNUSED(destPath);
    return false;
#else
    return QFile::link(QFileInfo(sourcePath).symLinkTarget(), destPath);
#endif
}

bool replaceWithBackup(const QString &destPath, const QString &newContentPath)
{
    QDir dir;
    if (!QFileInfo::exists(destPath))
        return dir.rename(newContentPath, destPath);

    const QString backupPath = temporarySiblingPath(destPath);
    if (!dir.rename(destPath, backupPath))
        return false; // couldn't get the original out of the way; nothing touched yet

    if (dir.rename(newContentPath, destPath)) {
        removeDebris(backupPath);
        return true;
    }

    dir.rename(backupPath, destPath);
    return false;
}

bool isDirectoryLink(const QFileInfo &info)
{
    // isSymbolicLink() rather than isSymLink(): the latter is also true for
    // Windows ".lnk" shortcut files, which are ordinary files to copy.
    return info.isJunction() || (info.isSymbolicLink() && info.isDir());
}

namespace {

QString comparablePath(const QString &path)
{
    // canonicalFilePath() resolves links and "..", but is empty for a path
    // that doesn't exist (yet); fall back to the cleaned absolute path.
    const QFileInfo info(path);
    QString result = info.canonicalFilePath();
    if (result.isEmpty())
        result = QDir::cleanPath(info.absoluteFilePath());
#ifdef Q_OS_WIN
    result = result.toLower();
#endif
    while (result.size() > 1 && result.endsWith(QLatin1Char('/')))
        result.chop(1);
    return result;
}

} // namespace

bool isSameOrInside(const QString &path, const QString &ancestor)
{
    const QString p = comparablePath(path);
    const QString a = comparablePath(ancestor);
    if (p == a)
        return true;
    return p.startsWith(a.endsWith(QLatin1Char('/')) ? a : a + QLatin1Char('/'));
}

bool isValidFileName(const QString &name)
{
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String(".."))
        return false;
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name.contains(QChar(0)))
        return false;
#ifdef Q_OS_WIN
    for (const QChar c : name) {
        if (c.unicode() < 32 || QStringLiteral("<>:\"|?*").contains(c))
            return false;
    }
    if (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
        return false;
#endif
    return true;
}

bool sameFileName(const QString &a, const QString &b)
{
#ifdef Q_OS_WIN
    return a.compare(b, Qt::CaseInsensitive) == 0;
#else
    return a == b;
#endif
}

bool sameContent(const QString &pathA, const QString &pathB, const QAtomicInt *cancelled)
{
    QFile fileA(pathA);
    QFile fileB(pathB);
    if (!fileA.open(QIODevice::ReadOnly) || !fileB.open(QIODevice::ReadOnly))
        return false;
    if (fileA.size() != fileB.size())
        return false;

    constexpr qint64 kChunk = 1 << 20;
    QByteArray bufferA(kChunk, Qt::Uninitialized);
    QByteArray bufferB(kChunk, Qt::Uninitialized);
    for (;;) {
        if (cancelled && cancelled->loadRelaxed() != 0)
            return false;
        const qint64 readA = fileA.read(bufferA.data(), kChunk);
        const qint64 readB = fileB.read(bufferB.data(), kChunk);
        if (readA < 0 || readA != readB)
            return false;
        if (readA == 0)
            return true;
        if (memcmp(bufferA.constData(), bufferB.constData(), static_cast<size_t>(readA)) != 0)
            return false;
    }
}

bool measureTree(const QString &path, TreeStats *stats, const QAtomicInt *cancelled)
{
    const QFileInfo info(path);
    if (isDirectoryLink(info))
        return true;
    if (!info.isDir()) {
        if (info.exists()) {
            ++stats->files;
            stats->bytes += info.size();
        }
        return true;
    }

    // No QDirIterator::Subdirectories: it would descend into junctions.
    QDirIterator it(path, kAllEntries);
    while (it.hasNext()) {
        if (cancelled && cancelled->loadRelaxed() != 0)
            return false;
        it.next();
        if (!measureTree(it.filePath(), stats, cancelled))
            return false;
    }
    return true;
}

#ifdef Q_OS_WIN

namespace {

struct CopyContext
{
    const QAtomicInt *cancelled;
    const ByteProgress *progress;
    qint64 reported = 0;
};

DWORD CALLBACK copyProgressRoutine(LARGE_INTEGER, LARGE_INTEGER totalTransferred, LARGE_INTEGER, LARGE_INTEGER, DWORD,
                                   DWORD, HANDLE, HANDLE, LPVOID data)
{
    auto *context = static_cast<CopyContext *>(data);
    if (context->cancelled && context->cancelled->loadRelaxed() != 0)
        return PROGRESS_CANCEL;
    if (*context->progress) {
        const qint64 delta = totalTransferred.QuadPart - context->reported;
        if (delta > 0) {
            context->reported = totalTransferred.QuadPart;
            (*context->progress)(delta);
        }
    }
    return PROGRESS_CONTINUE;
}

std::wstring nativeLongPath(const QString &path)
{
    QString native = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (native.startsWith(QLatin1String("\\\\")))
        native = QStringLiteral("\\\\?\\UNC\\") + native.mid(2);
    else
        native = QStringLiteral("\\\\?\\") + native;
    return native.toStdWString();
}

} // namespace

bool copyFile(const QString &sourcePath, const QString &destPath, const QAtomicInt *cancelled,
              const ByteProgress &progress, QString *error)
{
    // CopyFileEx rather than a read/write loop: it carries over attributes
    // (hidden, read-only), timestamps and alternate data streams, removes
    // its own partial output on failure or cancel, and reports progress.
    CopyContext context{cancelled, &progress};
    BOOL cancelFlag = FALSE;
    const std::wstring source = nativeLongPath(sourcePath);
    const std::wstring dest = nativeLongPath(destPath);
    if (CopyFileExW(source.c_str(), dest.c_str(), copyProgressRoutine, &context, &cancelFlag,
                    COPY_FILE_FAIL_IF_EXISTS)) {
        return true;
    }

    const DWORD code = GetLastError();
    if (error && code != ERROR_REQUEST_ABORTED) {
        wchar_t *message = nullptr;
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, code, 0, reinterpret_cast<wchar_t *>(&message), 0, nullptr);
        *error = message ? QString::fromWCharArray(message).trimmed() : QStringLiteral("error %1").arg(code);
        if (message)
            LocalFree(message);
    }
    return false;
}

#else

bool copyFile(const QString &sourcePath, const QString &destPath, const QAtomicInt *cancelled,
              const ByteProgress &progress, QString *error)
{
    const QFileInfo sourceInfo(sourcePath);

    // A symlink to a file is recreated as a link rather than followed.
    if (sourceInfo.isSymbolicLink()) {
        if (QFile::link(sourceInfo.symLinkTarget(), destPath))
            return true;
        if (error)
            *error = QCoreApplication::translate("FsUtil", "Could not create the link.");
        return false;
    }

    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly)) {
        if (error)
            *error = source.errorString();
        return false;
    }
    QFile dest(destPath);
    if (!dest.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        if (error)
            *error = dest.errorString();
        return false;
    }

    bool ok = true;
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    while (true) {
        if (cancelled && cancelled->loadRelaxed() != 0) {
            ok = false;
            break;
        }
        const qint64 read = source.read(buffer.data(), buffer.size());
        if (read < 0) {
            if (error)
                *error = source.errorString();
            ok = false;
            break;
        }
        if (read == 0)
            break;
        if (dest.write(buffer.constData(), read) != read) {
            if (error)
                *error = dest.errorString();
            ok = false;
            break;
        }
        if (progress)
            progress(read);
    }

    if (ok && !dest.flush()) {
        if (error)
            *error = dest.errorString();
        ok = false;
    }
    if (ok) {
        dest.setPermissions(source.permissions());
        dest.setFileTime(sourceInfo.lastModified(), QFileDevice::FileModificationTime);
    }
    dest.close();
    if (!ok)
        QFile::remove(destPath);
    return ok;
}

#endif

} // namespace FsUtil
