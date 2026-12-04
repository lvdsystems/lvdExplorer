#include "core/ops/foldercompare.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

class FolderCompareTest : public QObject
{
    Q_OBJECT

private slots:
    void classifiesOnlyInAOnlyInBDifferentAndIdentical();
    void recursiveComparisonListsNestedDifferences();
    void contentComparisonCatchesSameSizeChanges();
    void fileAgainstFolderIsAMismatch();
};

namespace {
void write(const QString &path, const QByteArray &content)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(content);
}
} // namespace

void FolderCompareTest::classifiesOnlyInAOnlyInBDifferentAndIdentical()
{
    QTemporaryDir dirA, dirB;
    QVERIFY(dirA.isValid() && dirB.isValid());

    write(QDir(dirA.path()).filePath(QStringLiteral("only_a.txt")), "a");
    write(QDir(dirB.path()).filePath(QStringLiteral("only_b.txt")), "b");

    const QString sameA = QDir(dirA.path()).filePath(QStringLiteral("same.txt"));
    const QString sameB = QDir(dirB.path()).filePath(QStringLiteral("same.txt"));
    write(sameA, "identical content");
    write(sameB, "identical content");
    // Written moments apart, so on filesystems with fine-grained mtime
    // resolution (NTFS: 100ns) they can otherwise land on different
    // timestamps by sheer chance, making differs() true intermittently
    // even though the content is byte-identical. Pin them to match so the
    // "identical" case is actually deterministic. setFileTime() requires
    // the file to be open to take effect -- silently does nothing
    // otherwise, which is exactly what made the first attempt at this
    // fix still flaky.
    QFile sameBFile(sameB);
    QVERIFY(sameBFile.open(QIODevice::ReadWrite));
    QVERIFY(sameBFile.setFileTime(QFileInfo(sameA).lastModified(), QFileDevice::FileModificationTime));
    sameBFile.close();

    write(QDir(dirA.path()).filePath(QStringLiteral("differs.txt")), "short");
    // Ensure a distinct mtime even on filesystems with coarse timestamp
    // resolution, so "differs" is detected by size difference regardless.
    write(QDir(dirB.path()).filePath(QStringLiteral("differs.txt")), "a longer piece of content");

    const QVector<FolderCompareEntry> entries = compareFolders(dirA.path(), dirB.path());
    QCOMPARE(entries.size(), 4);

    auto findEntry = [&](const QString &name) -> const FolderCompareEntry * {
        for (const auto &entry : entries) {
            if (entry.name == name)
                return &entry;
        }
        return nullptr;
    };

    const auto *onlyA = findEntry(QStringLiteral("only_a.txt"));
    QVERIFY(onlyA);
    QVERIFY(onlyA->onlyInA());
    QVERIFY(!onlyA->onlyInB());
    QVERIFY(!onlyA->differs());

    const auto *onlyB = findEntry(QStringLiteral("only_b.txt"));
    QVERIFY(onlyB);
    QVERIFY(onlyB->onlyInB());

    const auto *same = findEntry(QStringLiteral("same.txt"));
    QVERIFY(same);
    QVERIFY(!same->onlyInA() && !same->onlyInB() && !same->differs());

    const auto *differs = findEntry(QStringLiteral("differs.txt"));
    QVERIFY(differs);
    QVERIFY(differs->differs());
}

void FolderCompareTest::recursiveComparisonListsNestedDifferences()
{
    QTemporaryDir dirA, dirB;
    QVERIFY(dirA.isValid() && dirB.isValid());
    QVERIFY(QDir(dirA.path()).mkpath(QStringLiteral("shared/deep")));
    QVERIFY(QDir(dirB.path()).mkpath(QStringLiteral("shared/deep")));
    QVERIFY(QDir(dirA.path()).mkpath(QStringLiteral("only-a-dir/inner")));
    write(dirA.path() + QStringLiteral("/shared/deep/extra.txt"), "only on the A side");
    write(dirA.path() + QStringLiteral("/only-a-dir/inner/file.txt"), "x");
    write(dirA.path() + QStringLiteral("/shared/changed.txt"), "short");
    write(dirB.path() + QStringLiteral("/shared/changed.txt"), "much longer than that");

    // Not recursive: the shared folder is one entry and nothing inside it
    // is looked at.
    const QVector<FolderCompareEntry> flat = compareFolders(dirA.path(), dirB.path());
    QCOMPARE(flat.size(), 2);

    FolderCompareOptions options;
    options.recursive = true;
    const QVector<FolderCompareEntry> entries = compareFolders(dirA.path(), dirB.path(), options);
    QStringList names;
    for (const auto &entry : entries)
        names << entry.name;
    // A folder missing from one side is a single entry, not its contents.
    QCOMPARE(names, (QStringList{QStringLiteral("only-a-dir"), QStringLiteral("shared/changed.txt"),
                                 QStringLiteral("shared/deep/extra.txt")}));
    QVERIFY(entries.at(0).onlyInA() && entries.at(0).isDir);
    QVERIFY(entries.at(1).differs());
    QVERIFY(entries.at(2).onlyInA());
}

void FolderCompareTest::contentComparisonCatchesSameSizeChanges()
{
    QTemporaryDir dirA, dirB;
    QVERIFY(dirA.isValid() && dirB.isValid());
    const QString fileA = dirA.path() + QStringLiteral("/data.bin");
    const QString fileB = dirB.path() + QStringLiteral("/data.bin");
    write(fileA, "AAAA");
    write(fileB, "AABA");
    QFile handle(fileB);
    QVERIFY(handle.open(QIODevice::ReadWrite));
    QVERIFY(handle.setFileTime(QFileInfo(fileA).lastModified(), QFileDevice::FileModificationTime));
    handle.close();

    // Same size, same time: indistinguishable without reading them.
    QVERIFY(!compareFolders(dirA.path(), dirB.path()).first().differs());

    FolderCompareOptions options;
    options.compareContents = true;
    const QVector<FolderCompareEntry> entries = compareFolders(dirA.path(), dirB.path(), options);
    QCOMPARE(entries.size(), 1);
    QVERIFY(entries.first().contentChecked);
    QVERIFY(entries.first().differs());
}

void FolderCompareTest::fileAgainstFolderIsAMismatch()
{
    QTemporaryDir dirA, dirB;
    QVERIFY(dirA.isValid() && dirB.isValid());
    write(dirA.path() + QStringLiteral("/thing"), "a file");
    QVERIFY(QDir(dirB.path()).mkdir(QStringLiteral("thing")));

    FolderCompareOptions options;
    options.recursive = true;
    const QVector<FolderCompareEntry> entries = compareFolders(dirA.path(), dirB.path(), options);
    QCOMPARE(entries.size(), 1);
    QVERIFY(entries.first().typeMismatch);
    QVERIFY(entries.first().differs());
}

QTEST_GUILESS_MAIN(FolderCompareTest)
#include "foldercomparetest.moc"
