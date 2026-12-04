#pragma once

#include <QAtomicInt>
#include <QDir>
#include <QString>

#include <functional>

// Shared, UI-free building blocks for everything that walks or rewrites the
// real file system (FileOpTask, the archive reader/writer, folder sizes,
// search, compare). One place for these on purpose: the bugs they guard
// against -- recursive walks that silently skip hidden files, overwrites
// that destroy the destination before the replacement exists -- came from
// each caller having its own slightly different copy.
namespace FsUtil {

// Every recursive walk that copies, moves, sizes, archives or searches a
// tree must use this, never a bare QDir::AllEntries: without Hidden/System
// QDir skips dotfiles (Unix) and hidden-attribute entries (Windows, e.g.
// ".git"), and a Move that copies with such a filter and then deletes the
// source loses them.
inline constexpr QDir::Filters kAllEntries =
    QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
inline constexpr QDir::Filters kAllFiles = QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;

// A path, next to `path`, that nothing currently occupies.
QString temporarySiblingPath(const QString &path);

// "name.ext" -> "name (1).ext", skipping taken numbers. A directory's name
// is never split on a dot.
QString uniqueNumberedPath(const QString &path);

// Clears a read-only attribute first, so the removal can't fail on it.
bool removeFile(const QString &path);

// Deletes a file or a whole directory tree. Unlike QDir::removeRecursively()
// this never descends into a directory link (symlink/junction): the link
// itself is removed and whatever it points at is left alone.
bool removeTree(const QString &path);

// Best-effort removal of scratch output (file or directory tree).
void removeDebris(const QString &path);

// Recreates the link at sourcePath as destPath. Only supported where links
// are cheap and unprivileged (not Windows); returns false otherwise.
bool copyLink(const QString &sourcePath, const QString &destPath);

// Swaps `newContentPath` into `destPath`. An existing destPath is renamed
// aside and only removed once the new content has landed; any failure
// restores it.
bool replaceWithBackup(const QString &destPath, const QString &newContentPath);

// True for a link to a directory (symlink or Windows junction). Those are
// never descended into by copy/move/zip: following them can loop forever
// and would duplicate (or, on a Move, delete) content that lives elsewhere.
bool isDirectoryLink(const QFileInfo &info);

// True if `path` is `ancestor` itself or lies anywhere beneath it.
bool isSameOrInside(const QString &path, const QString &ancestor);

// Rejects empty names, path separators, "."/"..", and (on Windows) the
// characters and trailing dot/space the file system refuses.
bool isValidFileName(const QString &name);

// File-name equality with the platform's case rules.
bool sameFileName(const QString &a, const QString &b);

struct TreeStats
{
    qint64 files = 0;
    qint64 bytes = 0;
    bool operator==(const TreeStats &) const = default;
};

// Counts regular files and their bytes under `path` (a file counts as one).
// Directory links are not followed. Returns false if cancelled.
bool measureTree(const QString &path, TreeStats *stats, const QAtomicInt *cancelled = nullptr);

// Byte-for-byte comparison of two regular files. False if they differ, if
// either can't be read, or if cancelled (check the flag to tell).
bool sameContent(const QString &pathA, const QString &pathB, const QAtomicInt *cancelled = nullptr);

using ByteProgress = std::function<void(qint64 bytesJustCopied)>;

// Copies one regular file to a destination that must not exist yet,
// keeping its modification time and permissions/attributes. Cancellable
// mid-file; a cancelled or failed copy leaves no partial destination.
bool copyFile(const QString &sourcePath, const QString &destPath, const QAtomicInt *cancelled = nullptr,
              const ByteProgress &progress = {}, QString *error = nullptr);

} // namespace FsUtil
