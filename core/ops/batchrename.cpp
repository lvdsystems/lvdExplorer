#include "core/ops/batchrename.h"

#include "core/ops/fsutil.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

namespace BatchRename {

namespace {

// Folders have no extension: "my.folder" is all name.
QString baseNameOf(const QFileInfo &info)
{
    return info.isDir() ? info.fileName() : info.completeBaseName();
}

QString extensionOf(const QFileInfo &info)
{
    return info.isDir() ? QString() : info.suffix();
}

QString nameKey(const QString &name)
{
#ifdef Q_OS_WIN
    return name.toLower();
#else
    return name;
#endif
}

} // namespace

QString computeName(const Options &options, int index, const QString &sourcePath)
{
    const QFileInfo info(sourcePath);
    const QString base = baseNameOf(info);
    const QString extension = extensionOf(info);

    if (options.mode == Options::Mode::Pattern) {
        QString result = options.pattern;
        result.replace(QStringLiteral("{name}"), base);
        result.replace(QStringLiteral("{ext}"), extension);

        static const QRegularExpression counterRe(QStringLiteral("\\{n(?::(\\d+))?\\}"));
        QRegularExpressionMatch match;
        while ((match = counterRe.match(result)).hasMatch()) {
            const int width = match.captured(1).isEmpty() ? 1 : match.captured(1).toInt();
            const QString number = QString::number(index + options.startNumber).rightJustified(width, QLatin1Char('0'));
            result.replace(match.capturedStart(), match.capturedLength(), number);
        }
        // "{name}.{ext}" on something without an extension.
        while (extension.isEmpty() && result.endsWith(QLatin1Char('.')))
            result.chop(1);
        return result;
    }

    QString newBase = base;
    if (!options.find.isEmpty()) {
        if (options.regex) {
            const QRegularExpression re(options.find, options.caseSensitive ? QRegularExpression::NoPatternOption
                                                                              : QRegularExpression::CaseInsensitiveOption);
            if (re.isValid())
                newBase.replace(re, options.replace);
        } else {
            newBase.replace(options.find, options.replace,
                            options.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive);
        }
    }
    return extension.isEmpty() ? newBase : newBase + QLatin1Char('.') + extension;
}

QVector<Item> plan(const QStringList &paths, const Options &options)
{
    QVector<Item> items;
    items.reserve(paths.size());

    // Names that will be vacated by this very batch don't count as taken.
    QSet<QString> sourceKeys;
    for (const QString &path : paths)
        sourceKeys.insert(nameKey(QFileInfo(path).fileName()));

    QHash<QString, int> targetCount;
    for (int i = 0; i < paths.size(); ++i) {
        Item item;
        item.sourcePath = paths.at(i);
        item.newName = computeName(options, i, paths.at(i));
        const QString currentName = QFileInfo(item.sourcePath).fileName();
        if (item.newName == currentName)
            item.status = Status::Unchanged;
        else if (!FsUtil::isValidFileName(item.newName))
            item.status = Status::InvalidName;
        else
            item.status = Status::Ok;
        // An unchanged item still occupies its name.
        if (item.status != Status::InvalidName)
            ++targetCount[nameKey(item.newName)];
        items.append(item);
    }

    for (Item &item : items) {
        if (item.status != Status::Ok)
            continue;
        const QString key = nameKey(item.newName);
        if (targetCount.value(key) > 1) {
            item.status = Status::Duplicate;
            continue;
        }
        const QFileInfo sourceInfo(item.sourcePath);
        const QString targetPath = sourceInfo.absoluteDir().filePath(item.newName);
        const bool exists = QFileInfo::exists(targetPath) || QFileInfo(targetPath).isSymLink();
        // A case-only rename "exists" as itself on a case-insensitive file
        // system; so does a name another selected item is about to give up.
        if (exists && !sourceKeys.contains(key))
            item.status = Status::TargetExists;
    }

    // A duplicate with an unchanged item: flag the changing one(s) only --
    // already done above, since the unchanged item was counted.
    return items;
}

bool canApply(const QVector<Item> &items)
{
    bool anyRename = false;
    for (const Item &item : items) {
        if (item.status == Status::InvalidName || item.status == Status::Duplicate
            || item.status == Status::TargetExists) {
            return false;
        }
        if (item.status == Status::Ok)
            anyRename = true;
    }
    return anyRename;
}

int apply(const QVector<Item> &items, QStringList *failed, QStringList *renamedFrom, QStringList *renamedTo)
{
    struct Step
    {
        QString sourcePath;
        QString tempPath;
        QString finalPath;
    };

    // Phase 1: everything that changes moves to a temporary name, which
    // frees every name the batch is about to hand out.
    QDir dir;
    QVector<Step> steps;
    for (const Item &item : items) {
        if (item.status != Status::Ok)
            continue;
        const QFileInfo info(item.sourcePath);
        Step step;
        step.sourcePath = info.absoluteFilePath();
        step.finalPath = info.absoluteDir().filePath(item.newName);
        step.tempPath = FsUtil::temporarySiblingPath(step.sourcePath);
        if (dir.rename(step.sourcePath, step.tempPath))
            steps.append(step);
        else if (failed)
            failed->append(info.fileName());
    }

    // Phase 2: temporary name to final name. Anything that can't take its
    // final name goes back to the name it had.
    int renamed = 0;
    for (const Step &step : std::as_const(steps)) {
        if (dir.rename(step.tempPath, step.finalPath)) {
            ++renamed;
            if (renamedFrom)
                renamedFrom->append(step.sourcePath);
            if (renamedTo)
                renamedTo->append(step.finalPath);
            continue;
        }
        dir.rename(step.tempPath, step.sourcePath);
        if (failed)
            failed->append(QFileInfo(step.sourcePath).fileName());
    }
    return renamed;
}

} // namespace BatchRename
