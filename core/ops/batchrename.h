#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

// The logic behind the Batch Rename dialog, kept free of any UI so it can
// be tested: computing each new name, spotting names that would collide,
// and performing the renames so that swaps and chains (a -> b while
// b -> c) work.
namespace BatchRename {

struct Options
{
    enum class Mode { Pattern, FindReplace };
    Mode mode = Mode::Pattern;

    // Pattern mode. Tokens: {name} (base name), {ext} (extension, without
    // the dot), {n} / {n:3} (counter, optionally zero-padded). A pattern
    // that ends up with a trailing dot because the item has no extension
    // ("{name}.{ext}" on a folder) loses that dot.
    QString pattern = QStringLiteral("{name}.{ext}");
    int startNumber = 1;

    // Find & Replace mode: applied to the base name only, the extension is
    // kept as it is.
    QString find;
    QString replace;
    bool regex = false;
    bool caseSensitive = false;
};

enum class Status {
    Unchanged,     // new name equals the current one: nothing to do
    Ok,
    InvalidName,   // empty, or contains characters a file name can't
    Duplicate,     // two items would end up with the same name
    TargetExists,  // an item outside the selection already has that name
};

struct Item
{
    QString sourcePath;
    QString newName;
    Status status = Status::Unchanged;
};

QString computeName(const Options &options, int index, const QString &sourcePath);

// One Item per path, in order, with its status filled in.
QVector<Item> plan(const QStringList &paths, const Options &options);

// True if nothing in the plan blocks applying it and there is at least one
// rename to do.
bool canApply(const QVector<Item> &items);

// Performs every Ok rename. Goes through temporary names so that a name
// freed by one rename can be taken by another whatever the order. Items
// that could not be renamed keep their original name and are returned (by
// original file name) in *failed. Returns the number renamed.
// renamedFrom/renamedTo, if given, receive the full old and new path of
// each rename that went through (index-matched), for the undo history.
int apply(const QVector<Item> &items, QStringList *failed, QStringList *renamedFrom = nullptr,
          QStringList *renamedTo = nullptr);

} // namespace BatchRename
