#include "core/ops/batchrename.h"
#include "core/ops/fsutil.h"
#include "core/search/duplicatefinder.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

// FsUtil's path/name helpers and the Batch Rename planner -- the pure
// logic the file-operation and rename UIs lean on.
class FsUtilTest : public QObject
{
    Q_OBJECT

private slots:
    void isSameOrInsideHandlesSiblingsWithSharedPrefix();
    void validatesFileNames();
    void removeTreeDeletesHiddenEntries();
    void replaceWithBackupRestoresOnFailure();
    void sameContentComparesBytes();
    void findsDuplicatesByContent();
    void duplicateSearchRespectsRecursiveFlag();

    void defaultPatternKeepsExtension();
    void patternDropsTrailingDotWithoutExtension();
    void counterAndPadding();
    void findReplaceKeepsExtension();
    void detectsDuplicateTargets();
    void detectsExistingTarget();
    void swapsNamesBetweenTwoFiles();
    void invalidNamesBlockApply();

private:
    static void touch(const QString &path, const QByteArray &content = "x")
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }
    static QByteArray read(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<unreadable>");
    }
};

void FsUtilTest::isSameOrInsideHandlesSiblingsWithSharedPrefix()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString a = QDir(dir.path()).filePath(QStringLiteral("data"));
    const QString sibling = QDir(dir.path()).filePath(QStringLiteral("data-backup"));
    QVERIFY(QDir().mkpath(a + QStringLiteral("/sub/deeper")));
    QVERIFY(QDir().mkpath(sibling));

    QVERIFY(FsUtil::isSameOrInside(a, a));
    QVERIFY(FsUtil::isSameOrInside(a + QStringLiteral("/sub"), a));
    QVERIFY(FsUtil::isSameOrInside(a + QStringLiteral("/sub/deeper"), a));
    QVERIFY(FsUtil::isSameOrInside(a + QStringLiteral("/not-created-yet"), a));
    // "data-backup" starts with "data" but is not inside it.
    QVERIFY(!FsUtil::isSameOrInside(sibling, a));
    QVERIFY(!FsUtil::isSameOrInside(dir.path(), a));
}

void FsUtilTest::validatesFileNames()
{
    QVERIFY(FsUtil::isValidFileName(QStringLiteral("report.txt")));
    QVERIFY(FsUtil::isValidFileName(QStringLiteral(".gitignore")));
    QVERIFY(!FsUtil::isValidFileName(QString()));
    QVERIFY(!FsUtil::isValidFileName(QStringLiteral("..")));
    QVERIFY(!FsUtil::isValidFileName(QStringLiteral("a/b")));
    QVERIFY(!FsUtil::isValidFileName(QStringLiteral("a\\b")));
#ifdef Q_OS_WIN
    QVERIFY(!FsUtil::isValidFileName(QStringLiteral("what?.txt")));
    QVERIFY(!FsUtil::isValidFileName(QStringLiteral("trailing.")));
#endif
}

void FsUtilTest::removeTreeDeletesHiddenEntries()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath(QStringLiteral("tree"));
    QVERIFY(QDir().mkpath(root + QStringLiteral("/.git")));
    touch(root + QStringLiteral("/.git/config"));
    touch(root + QStringLiteral("/.hidden"));
    QVERIFY(FsUtil::removeTree(root));
    QVERIFY(!QFileInfo::exists(root));
}

void FsUtilTest::replaceWithBackupRestoresOnFailure()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dest = QDir(dir.path()).filePath(QStringLiteral("dest.txt"));
    touch(dest, "original");

    // The replacement doesn't exist, so the swap fails after the original
    // has already been moved aside -- it must come back.
    QVERIFY(!FsUtil::replaceWithBackup(dest, QDir(dir.path()).filePath(QStringLiteral("missing.tmp"))));
    QCOMPARE(read(dest), QByteArray("original"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden), QStringList{QStringLiteral("dest.txt")});

    const QString replacement = QDir(dir.path()).filePath(QStringLiteral("new.tmp"));
    touch(replacement, "replacement");
    QVERIFY(FsUtil::replaceWithBackup(dest, replacement));
    QCOMPARE(read(dest), QByteArray("replacement"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden), QStringList{QStringLiteral("dest.txt")});
}

void FsUtilTest::defaultPatternKeepsExtension()
{
    // Regression test: the default pattern used to be "{name}", so pressing
    // Apply without touching anything stripped every extension.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("photo.jpg"));
    touch(path);

    const BatchRename::Options options;
    QCOMPARE(BatchRename::computeName(options, 0, path), QStringLiteral("photo.jpg"));
    const QVector<BatchRename::Item> items = BatchRename::plan({path}, options);
    QCOMPARE(items.first().status, BatchRename::Status::Unchanged);
    QVERIFY(!BatchRename::canApply(items));
}

void FsUtilTest::patternDropsTrailingDotWithoutExtension()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = QDir(dir.path()).filePath(QStringLiteral("README"));
    const QString folder = QDir(dir.path()).filePath(QStringLiteral("my.folder"));
    touch(file);
    QVERIFY(QDir().mkpath(folder));

    BatchRename::Options options;
    options.pattern = QStringLiteral("x-{name}.{ext}");
    QCOMPARE(BatchRename::computeName(options, 0, file), QStringLiteral("x-README"));
    // A folder's dot is part of its name, not an extension.
    QCOMPARE(BatchRename::computeName(options, 0, folder), QStringLiteral("x-my.folder"));
}

void FsUtilTest::counterAndPadding()
{
    BatchRename::Options options;
    options.pattern = QStringLiteral("img_{n:3}.{ext}");
    options.startNumber = 7;
    QCOMPARE(BatchRename::computeName(options, 0, QStringLiteral("/x/a.png")), QStringLiteral("img_007.png"));
    QCOMPARE(BatchRename::computeName(options, 5, QStringLiteral("/x/b.png")), QStringLiteral("img_012.png"));
}

void FsUtilTest::findReplaceKeepsExtension()
{
    BatchRename::Options options;
    options.mode = BatchRename::Options::Mode::FindReplace;
    options.find = QStringLiteral("txt");
    options.replace = QStringLiteral("doc");
    // Only the base name is searched: the ".txt" extension stays.
    QCOMPARE(BatchRename::computeName(options, 0, QStringLiteral("/x/txt-notes.txt")), QStringLiteral("doc-notes.txt"));
}

void FsUtilTest::detectsDuplicateTargets()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString a = QDir(dir.path()).filePath(QStringLiteral("a.txt"));
    const QString b = QDir(dir.path()).filePath(QStringLiteral("b.txt"));
    touch(a);
    touch(b);

    BatchRename::Options options;
    options.pattern = QStringLiteral("same.{ext}");
    const QVector<BatchRename::Item> items = BatchRename::plan({a, b}, options);
    QCOMPARE(items.at(0).status, BatchRename::Status::Duplicate);
    QCOMPARE(items.at(1).status, BatchRename::Status::Duplicate);
    QVERIFY(!BatchRename::canApply(items));
}

void FsUtilTest::detectsExistingTarget()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString a = QDir(dir.path()).filePath(QStringLiteral("a.txt"));
    const QString b = QDir(dir.path()).filePath(QStringLiteral("b.txt"));
    touch(a);
    touch(b);
    touch(QDir(dir.path()).filePath(QStringLiteral("x-a.txt"))); // not part of the selection

    BatchRename::Options options;
    options.pattern = QStringLiteral("x-{name}.{ext}");
    const QVector<BatchRename::Item> items = BatchRename::plan({a, b}, options);
    QCOMPARE(items.at(0).status, BatchRename::Status::TargetExists);
    QCOMPARE(items.at(1).status, BatchRename::Status::Ok);
    QVERIFY(!BatchRename::canApply(items));
}

void FsUtilTest::swapsNamesBetweenTwoFiles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString a = QDir(dir.path()).filePath(QStringLiteral("a.txt"));
    const QString b = QDir(dir.path()).filePath(QStringLiteral("b.txt"));
    touch(a, "was a");
    touch(b, "was b");

    // a -> b and b -> a: impossible in any single order, fine in two phases.
    QVector<BatchRename::Item> items = {
        {a, QStringLiteral("b.txt"), BatchRename::Status::Ok},
        {b, QStringLiteral("a.txt"), BatchRename::Status::Ok},
    };
    QStringList failed;
    QCOMPARE(BatchRename::apply(items, &failed), 2);
    QVERIFY(failed.isEmpty());
    QCOMPARE(read(a), QByteArray("was b"));
    QCOMPARE(read(b), QByteArray("was a"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 2);
}

void FsUtilTest::invalidNamesBlockApply()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString a = QDir(dir.path()).filePath(QStringLiteral("a.txt"));
    touch(a);

    BatchRename::Options options;
    options.pattern = QStringLiteral("sub/{name}.{ext}");
    const QVector<BatchRename::Item> items = BatchRename::plan({a}, options);
    QCOMPARE(items.first().status, BatchRename::Status::InvalidName);
    QVERIFY(!BatchRename::canApply(items));
}

void FsUtilTest::sameContentComparesBytes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString a = dir.filePath(QStringLiteral("a"));
    const QString b = dir.filePath(QStringLiteral("b"));
    const QString c = dir.filePath(QStringLiteral("c"));
    touch(a, QByteArray(300000, 'x'));
    touch(b, QByteArray(300000, 'x'));
    QByteArray changed(300000, 'x');
    changed[299999] = 'y';
    touch(c, changed);

    QVERIFY(FsUtil::sameContent(a, b));
    QVERIFY(!FsUtil::sameContent(a, c));
    QVERIFY(!FsUtil::sameContent(a, dir.filePath(QStringLiteral("missing"))));
}

void FsUtilTest::findsDuplicatesByContent()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("sub/.hidden")));

    // Bigger than the 64 KiB head, identical up to the very last byte: only
    // the full-file pass can tell the odd one out.
    const QByteArray big(200000, 'b');
    QByteArray bigButDifferent = big;
    bigButDifferent[199999] = 'c';
    touch(dir.filePath(QStringLiteral("big1.bin")), big);
    touch(dir.filePath(QStringLiteral("sub/big2.bin")), big);
    touch(dir.filePath(QStringLiteral("sub/.hidden/big3.bin")), big);
    touch(dir.filePath(QStringLiteral("big-odd.bin")), bigButDifferent);

    touch(dir.filePath(QStringLiteral("small1.txt")), "same words");
    touch(dir.filePath(QStringLiteral("sub/small2.txt")), "same words");
    touch(dir.filePath(QStringLiteral("small-odd.txt")), "SAME WORDS"); // same size
    touch(dir.filePath(QStringLiteral("unique.txt")), "nothing like the others");
    touch(dir.filePath(QStringLiteral("empty1")), "");
    touch(dir.filePath(QStringLiteral("empty2")), "");

    const QVector<DuplicateGroup> groups = findDuplicates(dir.path(), /*recursive=*/true);
    QCOMPARE(groups.size(), 2);
    // Largest waste first.
    QCOMPARE(groups.at(0).size, qint64(200000));
    QCOMPARE(groups.at(0).paths.size(), 3);
    QCOMPARE(groups.at(0).wastedBytes(), qint64(400000));
    QCOMPARE(groups.at(1).paths.size(), 2);
    for (const QString &path : groups.at(0).paths)
        QVERIFY(!path.endsWith(QStringLiteral("big-odd.bin")));
    for (const QString &path : groups.at(1).paths)
        QVERIFY(path.endsWith(QStringLiteral("small1.txt")) || path.endsWith(QStringLiteral("small2.txt")));
}

void FsUtilTest::duplicateSearchRespectsRecursiveFlag()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("sub")));
    touch(dir.filePath(QStringLiteral("a.txt")), "content");
    touch(dir.filePath(QStringLiteral("sub/b.txt")), "content");

    QVERIFY(findDuplicates(dir.path(), /*recursive=*/false).isEmpty());
    QCOMPARE(findDuplicates(dir.path(), /*recursive=*/true).size(), 1);

    QAtomicInt cancelled(1);
    QVERIFY(findDuplicates(dir.path(), true, &cancelled).isEmpty());
}

QTEST_GUILESS_MAIN(FsUtilTest)
#include "fsutiltest.moc"
