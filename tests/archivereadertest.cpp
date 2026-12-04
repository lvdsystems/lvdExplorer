#include "core/archive/archivecreatetask.h"
#include "core/archive/archiveextractalltask.h"
#include "core/archive/archivereader.h"
#include "core/archive/archivewriter.h"
#include "core/fsmodel/archivescantask.h"

#include <archive.h>
#include <archive_entry.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <cstring>

class ArchiveReaderTest : public QObject
{
    Q_OBJECT

private slots:
    void listsFilesAndSynthesizesFolders();
    void extractsSelectedFileOnly();
    void extractsFolderRecursively();
    void rejectsMissingFile();
    void splitsVirtualPathsInsideArchives();
    void scanListsOnlyDirectChildrenOfEachFolder();
    void extractAllTaskExtractsEveryTopLevelEntry();
    void extractAllTaskReportsErrorForMissingArchive();
    void createsZipFromFileAndFolder();
    void createZipTaskReportsErrorForMissingSource();
    void extractNeverOverwritesWithSkipPolicy();
    void extractOverwriteAndKeepBothPolicies();
    void extractAllTaskSkipsExistingFilesWhenNotAsking();
    void failedZipCreationKeepsExistingZip();
    void zipIncludesHiddenFilesAndExcludesItself();
    void recognizesTarFamilyNames();
    void addsToExistingZipKeepingAndReplacingEntries();
    void addToExistingLeavesArchiveAloneOnFailure();
    void extractsPasswordProtectedZip();
};

namespace {

// Builds a small ZIP with libarchive's own writer so the test doesn't need a
// checked-in binary fixture.
bool writeZip(const QString &zipPath)
{
    archive *a = archive_write_new();
    archive_write_set_format_zip(a);
#ifdef _WIN32
    if (archive_write_open_filename_w(a, reinterpret_cast<const wchar_t *>(zipPath.utf16())) != ARCHIVE_OK)
        return false;
#else
    if (archive_write_open_filename(a, QFile::encodeName(zipPath).constData()) != ARCHIVE_OK)
        return false;
#endif

    const struct Item {
        const char *path;
        const char *content; // nullptr for a directory
    } items[] = {
        {"top.txt", "top level"},
        {"docs/readme.md", "readme body"},
        {"docs/deep/notes.txt", "deep notes"},
    };

    for (const Item &item : items) {
        archive_entry *entry = archive_entry_new();
        archive_entry_set_pathname(entry, item.path);
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, 0644);
        archive_entry_set_size(entry, static_cast<la_int64_t>(strlen(item.content)));
        archive_entry_set_mtime(entry, 1700000000, 0);
        archive_write_header(a, entry);
        archive_write_data(a, item.content, strlen(item.content));
        archive_entry_free(entry);
    }

    archive_write_close(a);
    archive_write_free(a);
    return true;
}

QString readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readAll());
}

} // namespace

void ArchiveReaderTest::listsFilesAndSynthesizesFolders()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString zipPath = QDir(dir.path()).filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeZip(zipPath));

    QVector<ArchiveEntry> entries;
    QString error;
    QVERIFY2(ArchiveReader::list(zipPath, &entries, &error), qPrintable(error));

    QStringList files;
    QStringList folders;
    for (const ArchiveEntry &entry : std::as_const(entries)) {
        if (entry.isDir)
            folders << entry.path;
        else
            files << entry.path;
    }
    QVERIFY(files.contains(QStringLiteral("top.txt")));
    QVERIFY(files.contains(QStringLiteral("docs/readme.md")));
    QVERIFY(files.contains(QStringLiteral("docs/deep/notes.txt")));
    // No explicit folder entries were written, so both must be synthesized.
    QVERIFY(folders.contains(QStringLiteral("docs")));
    QVERIFY(folders.contains(QStringLiteral("docs/deep")));
}

void ArchiveReaderTest::extractsSelectedFileOnly()
{
    QTemporaryDir archiveDir;
    QTemporaryDir outDir;
    QVERIFY(archiveDir.isValid() && outDir.isValid());
    const QString zipPath = QDir(archiveDir.path()).filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeZip(zipPath));

    QStringList extracted;
    QString error;
    QVERIFY2(ArchiveReader::extract(zipPath, {QStringLiteral("top.txt")}, outDir.path(), &extracted, &error),
             qPrintable(error));

    QCOMPARE(extracted.size(), 1);
    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("top.txt"))), QStringLiteral("top level"));
    QVERIFY(!QFile::exists(QDir(outDir.path()).filePath(QStringLiteral("docs/readme.md"))));
}

void ArchiveReaderTest::extractsFolderRecursively()
{
    QTemporaryDir archiveDir;
    QTemporaryDir outDir;
    QVERIFY(archiveDir.isValid() && outDir.isValid());
    const QString zipPath = QDir(archiveDir.path()).filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeZip(zipPath));

    QStringList extracted;
    QString error;
    QVERIFY2(ArchiveReader::extract(zipPath, {QStringLiteral("docs")}, outDir.path(), &extracted, &error),
             qPrintable(error));

    QCOMPARE(extracted.size(), 2);
    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("docs/readme.md"))), QStringLiteral("readme body"));
    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("docs/deep/notes.txt"))),
             QStringLiteral("deep notes"));
    QVERIFY(!QFile::exists(QDir(outDir.path()).filePath(QStringLiteral("top.txt"))));
}

void ArchiveReaderTest::rejectsMissingFile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVector<ArchiveEntry> entries;
    QString error;
    QVERIFY(!ArchiveReader::list(QDir(dir.path()).filePath(QStringLiteral("missing.zip")), &entries, &error));
    QVERIFY(!error.isEmpty());
}

void ArchiveReaderTest::splitsVirtualPathsInsideArchives()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString zipPath = QDir(dir.path()).filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeZip(zipPath));

    QString archive;
    QString inner;
    QVERIFY(ArchiveReader::splitArchivePath(zipPath, &archive, &inner));
    QCOMPARE(archive, zipPath);
    QVERIFY(inner.isEmpty());

    const QString deep = zipPath + QStringLiteral("/docs/deep");
    QVERIFY(ArchiveReader::splitArchivePath(deep, &archive, &inner));
    QCOMPARE(archive, zipPath);
    QCOMPARE(inner, QStringLiteral("docs/deep"));

    // A real folder is never treated as an archive, even if its name ends in .zip.
    QVERIFY(!ArchiveReader::splitArchivePath(dir.path(), nullptr, nullptr));
    QVERIFY(!ArchiveReader::splitArchivePath(QDir(dir.path()).filePath(QStringLiteral("nothing/here")), nullptr,
                                             nullptr));
}

void ArchiveReaderTest::scanListsOnlyDirectChildrenOfEachFolder()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString zipPath = QDir(dir.path()).filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeZip(zipPath));

    auto collect = [&](const QString &inner) {
        QStringList names;
        auto cancel = QSharedPointer<QAtomicInt>::create(0);
        ArchiveScanTask task(zipPath, inner, 1, cancel);
        QObject::connect(&task, &ArchiveScanTask::batchReady, [&names](int, const QVector<FileEntry> &entries) {
            for (const FileEntry &entry : entries)
                names << (entry.isDir ? entry.name + QStringLiteral("/") : entry.name);
        });
        task.run();
        names.sort();
        return names;
    };

    QCOMPARE(collect(QString()), (QStringList{QStringLiteral("docs/"), QStringLiteral("top.txt")}));
    QCOMPARE(collect(QStringLiteral("docs")), (QStringList{QStringLiteral("deep/"), QStringLiteral("readme.md")}));
}

void ArchiveReaderTest::extractAllTaskExtractsEveryTopLevelEntry()
{
    QTemporaryDir archiveDir;
    QTemporaryDir outDir;
    QVERIFY(archiveDir.isValid() && outDir.isValid());
    const QString zipPath = QDir(archiveDir.path()).filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeZip(zipPath));

    QStringList resultPaths;
    QString error;
    ArchiveExtractAllTask task(zipPath, outDir.path());
    QObject::connect(&task, &ArchiveExtractAllTask::finished,
                      [&](const QStringList &paths, const QString &err) {
                          resultPaths = paths;
                          error = err;
                      });
    task.run();

    QVERIFY2(error.isEmpty(), qPrintable(error));
    // "top.txt" and "docs" are the only top-level entries -- "docs/readme.md"
    // and "docs/deep/notes.txt" come along as part of "docs", not as
    // separate top-level results.
    resultPaths.sort();
    QStringList expected = {QDir(outDir.path()).filePath(QStringLiteral("docs")),
                             QDir(outDir.path()).filePath(QStringLiteral("top.txt"))};
    expected.sort();
    QCOMPARE(resultPaths, expected);

    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("top.txt"))), QStringLiteral("top level"));
    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("docs/deep/notes.txt"))),
             QStringLiteral("deep notes"));
}

void ArchiveReaderTest::extractAllTaskReportsErrorForMissingArchive()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QStringList resultPaths;
    QString error;
    ArchiveExtractAllTask task(QDir(dir.path()).filePath(QStringLiteral("missing.zip")), dir.path());
    QObject::connect(&task, &ArchiveExtractAllTask::finished,
                      [&](const QStringList &paths, const QString &err) {
                          resultPaths = paths;
                          error = err;
                      });
    task.run();

    QVERIFY(!error.isEmpty());
    QVERIFY(resultPaths.isEmpty());
}

void ArchiveReaderTest::createsZipFromFileAndFolder()
{
    QTemporaryDir sourceDir;
    QTemporaryDir outDir;
    QVERIFY(sourceDir.isValid() && outDir.isValid());

    const QString topFile = QDir(sourceDir.path()).filePath(QStringLiteral("top.txt"));
    QFile topFileHandle(topFile);
    QVERIFY(topFileHandle.open(QIODevice::WriteOnly));
    topFileHandle.write("top level");
    topFileHandle.close();

    const QString docsDir = QDir(sourceDir.path()).filePath(QStringLiteral("docs"));
    QDir().mkpath(docsDir);
    const QString readme = QDir(docsDir).filePath(QStringLiteral("readme.md"));
    QFile readmeFile(readme);
    QVERIFY(readmeFile.open(QIODevice::WriteOnly));
    readmeFile.write("readme body");
    readmeFile.close();

    const QString zipPath = QDir(outDir.path()).filePath(QStringLiteral("made.zip"));
    QString error;
    QVERIFY2(ArchiveWriter::createZip(zipPath, {topFile, docsDir}, &error), qPrintable(error));
    QVERIFY(QFile::exists(zipPath));

    // Round-trip through ArchiveReader to confirm the zip is well-formed
    // and has exactly the entries expected -- "top.txt" as a top-level
    // file, "docs" as a top-level folder with "readme.md" nested under it.
    QVector<ArchiveEntry> entries;
    QVERIFY2(ArchiveReader::list(zipPath, &entries, &error), qPrintable(error));

    QStringList files;
    QStringList folders;
    for (const ArchiveEntry &entry : std::as_const(entries)) {
        if (entry.isDir)
            folders << entry.path;
        else
            files << entry.path;
    }
    QVERIFY(files.contains(QStringLiteral("top.txt")));
    QVERIFY(files.contains(QStringLiteral("docs/readme.md")));
    QVERIFY(folders.contains(QStringLiteral("docs")));

    QStringList extracted;
    QVERIFY2(ArchiveReader::extract(zipPath, {QStringLiteral("top.txt"), QStringLiteral("docs")}, outDir.path(),
                                     &extracted, &error),
             qPrintable(error));
    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("top.txt"))), QStringLiteral("top level"));
    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("docs/readme.md"))),
             QStringLiteral("readme body"));
}

void ArchiveReaderTest::createZipTaskReportsErrorForMissingSource()
{
    QTemporaryDir sourceDir;
    QTemporaryDir outDir;
    QVERIFY(sourceDir.isValid() && outDir.isValid());

    const QString missingSource = QDir(sourceDir.path()).filePath(QStringLiteral("nope.txt")); // never created
    const QString zipPath = QDir(outDir.path()).filePath(QStringLiteral("made.zip"));

    QString resultZipPath = QStringLiteral("unset");
    QString error;
    ArchiveCreateTask task(zipPath, {missingSource});
    QObject::connect(&task, &ArchiveCreateTask::finished, [&](const QString &path, const QString &err) {
        resultZipPath = path;
        error = err;
    });
    task.run();

    QVERIFY(!error.isEmpty());
    QVERIFY(resultZipPath.isEmpty());
    // A half-written zip must not be left behind on failure.
    QVERIFY(!QFile::exists(zipPath));
}

namespace {
void writeFile(const QString &path, const QByteArray &content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(content);
}
} // namespace

void ArchiveReaderTest::extractNeverOverwritesWithSkipPolicy()
{
    QTemporaryDir archiveDir, outDir;
    QVERIFY(archiveDir.isValid() && outDir.isValid());
    const QString zipPath = QDir(archiveDir.path()).filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeZip(zipPath));
    const QString existing = QDir(outDir.path()).filePath(QStringLiteral("top.txt"));
    writeFile(existing, "mine, do not touch");

    ArchiveExtractOptions options;
    options.existing = ExistingFilePolicy::Skip;
    QStringList extracted;
    QString error;
    QVERIFY2(ArchiveReader::extract(zipPath, {QStringLiteral("top.txt"), QStringLiteral("docs")}, outDir.path(),
                                     &extracted, &error, options),
             qPrintable(error));

    QCOMPARE(readFile(existing), QStringLiteral("mine, do not touch"));
    // The rest of the archive still comes out.
    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("docs/readme.md"))), QStringLiteral("readme body"));
    // And no scratch files are left next to the results.
    QCOMPARE(QDir(outDir.path()).entryList({QStringLiteral("*.lvdexplorer-tmp*")}, QDir::Files | QDir::Hidden).size(), 0);
}

void ArchiveReaderTest::extractOverwriteAndKeepBothPolicies()
{
    QTemporaryDir archiveDir, outDir;
    QVERIFY(archiveDir.isValid() && outDir.isValid());
    const QString zipPath = QDir(archiveDir.path()).filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeZip(zipPath));
    const QString existing = QDir(outDir.path()).filePath(QStringLiteral("top.txt"));
    writeFile(existing, "old");

    QStringList extracted;
    QString error;
    ArchiveExtractOptions keepBoth;
    keepBoth.existing = ExistingFilePolicy::KeepBoth;
    QVERIFY2(ArchiveReader::extract(zipPath, {QStringLiteral("top.txt")}, outDir.path(), &extracted, &error, keepBoth),
             qPrintable(error));
    QCOMPARE(readFile(existing), QStringLiteral("old"));
    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("top (1).txt"))), QStringLiteral("top level"));

    ArchiveExtractOptions overwrite;
    overwrite.existing = ExistingFilePolicy::Overwrite;
    QVERIFY2(ArchiveReader::extract(zipPath, {QStringLiteral("top.txt")}, outDir.path(), &extracted, &error, overwrite),
             qPrintable(error));
    QCOMPARE(readFile(existing), QStringLiteral("top level"));
}

void ArchiveReaderTest::extractAllTaskSkipsExistingFilesWhenNotAsking()
{
    // "Extract Here" must never truncate a file that is already there
    // without the user having said so. With no prompt available (as here),
    // existing files are left alone.
    QTemporaryDir archiveDir, outDir;
    QVERIFY(archiveDir.isValid() && outDir.isValid());
    const QString zipPath = QDir(archiveDir.path()).filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeZip(zipPath));
    const QString existing = QDir(outDir.path()).filePath(QStringLiteral("docs/readme.md"));
    writeFile(existing, "my own readme");

    QString error = QStringLiteral("unset");
    ArchiveExtractAllTask task(zipPath, outDir.path());
    QObject::connect(&task, &ArchiveExtractAllTask::finished,
                      [&](const QStringList &, const QString &err) { error = err; });
    task.run();

    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(readFile(existing), QStringLiteral("my own readme"));
    QCOMPARE(readFile(QDir(outDir.path()).filePath(QStringLiteral("top.txt"))), QStringLiteral("top level"));
}

void ArchiveReaderTest::failedZipCreationKeepsExistingZip()
{
    // Regression test: the zip used to be written straight onto its final
    // path and removed on failure -- overwriting an existing archive and
    // then failing destroyed the old one too.
    QTemporaryDir sourceDir, outDir;
    QVERIFY(sourceDir.isValid() && outDir.isValid());
    const QString zipPath = QDir(outDir.path()).filePath(QStringLiteral("made.zip"));
    writeFile(zipPath, "the previous archive");

    QString error;
    const QString missingSource = QDir(sourceDir.path()).filePath(QStringLiteral("nope.txt"));
    QVERIFY(!ArchiveWriter::createZip(zipPath, {missingSource}, &error));
    QVERIFY(!error.isEmpty());

    QCOMPARE(readFile(zipPath), QStringLiteral("the previous archive"));
    QCOMPARE(QDir(outDir.path()).entryList(QDir::Files | QDir::Hidden), QStringList{QStringLiteral("made.zip")});
}

void ArchiveReaderTest::zipIncludesHiddenFilesAndExcludesItself()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = QDir(dir.path()).filePath(QStringLiteral("project"));
    writeFile(folder + QStringLiteral("/visible.txt"), "v");
    writeFile(folder + QStringLiteral("/.hidden.txt"), "h");
    writeFile(folder + QStringLiteral("/.git/config"), "c");

    // The archive is created *inside* the folder being zipped.
    const QString zipPath = folder + QStringLiteral("/project.zip");
    QString error;
    QVERIFY2(ArchiveWriter::createZip(zipPath, {folder}, &error), qPrintable(error));

    QVector<ArchiveEntry> entries;
    QVERIFY2(ArchiveReader::list(zipPath, &entries, &error), qPrintable(error));
    QStringList files;
    for (const ArchiveEntry &entry : std::as_const(entries)) {
        if (!entry.isDir)
            files << entry.path;
    }
    files.sort();
    QCOMPARE(files, (QStringList{QStringLiteral("project/.git/config"), QStringLiteral("project/.hidden.txt"),
                                  QStringLiteral("project/visible.txt")}));
}

void ArchiveReaderTest::recognizesTarFamilyNames()
{
    QVERIFY(ArchiveReader::isArchiveFile(QStringLiteral("a.zip")));
    QVERIFY(ArchiveReader::isArchiveFile(QStringLiteral("a.TAR.GZ")));
    QVERIFY(ArchiveReader::isArchiveFile(QStringLiteral("a.tgz")));
    QVERIFY(ArchiveReader::isArchiveFile(QStringLiteral("a.tar.xz")));
    QVERIFY(!ArchiveReader::isArchiveFile(QStringLiteral("a.gz")));
    QVERIFY(!ArchiveReader::isArchiveFile(QStringLiteral(".zip")));
    QVERIFY(!ArchiveReader::isArchiveFile(QStringLiteral("a.txt")));
}

void ArchiveReaderTest::addsToExistingZipKeepingAndReplacingEntries()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString zipPath = dir.filePath(QStringLiteral("grow.zip"));
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("docs")));
    auto write = [](const QString &path, const QByteArray &content) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    };
    write(dir.filePath(QStringLiteral("docs/a.txt")), "first a");
    write(dir.filePath(QStringLiteral("keep.txt")), "kept as it was");

    QString error;
    QVERIFY2(ArchiveWriter::create(zipPath, {dir.filePath(QStringLiteral("docs")), dir.filePath(QStringLiteral("keep.txt"))},
                                   &error),
             qPrintable(error));

    // Second round: a new file, and "docs" again with different content.
    write(dir.filePath(QStringLiteral("docs/a.txt")), "second a");
    write(dir.filePath(QStringLiteral("docs/b.txt")), "new b");
    write(dir.filePath(QStringLiteral("extra.txt")), "extra");
    QVERIFY(QFile::remove(dir.filePath(QStringLiteral("keep.txt")))); // only the archive has it now

    ArchiveWriteOptions options;
    options.addToExisting = true;
    QVERIFY2(ArchiveWriter::create(zipPath, {dir.filePath(QStringLiteral("docs")), dir.filePath(QStringLiteral("extra.txt"))},
                                   &error, options),
             qPrintable(error));

    QVector<ArchiveEntry> entries;
    QVERIFY(ArchiveReader::list(zipPath, &entries, &error));
    QStringList files;
    for (const ArchiveEntry &entry : entries) {
        if (!entry.isDir)
            files << entry.path;
    }
    files.sort();
    // No duplicate "docs/a.txt": the re-added folder replaced the old one.
    QCOMPARE(files, (QStringList{QStringLiteral("docs/a.txt"), QStringLiteral("docs/b.txt"),
                                 QStringLiteral("extra.txt"), QStringLiteral("keep.txt")}));

    QTemporaryDir out;
    QVERIFY(out.isValid());
    QStringList extracted;
    QVERIFY(ArchiveReader::extract(zipPath, {QStringLiteral("docs"), QStringLiteral("keep.txt")}, out.path(),
                                   &extracted, &error));
    QFile a(out.filePath(QStringLiteral("docs/a.txt")));
    QVERIFY(a.open(QIODevice::ReadOnly));
    QCOMPARE(a.readAll(), QByteArray("second a"));
    QFile keep(out.filePath(QStringLiteral("keep.txt")));
    QVERIFY(keep.open(QIODevice::ReadOnly));
    QCOMPARE(keep.readAll(), QByteArray("kept as it was"));
}

void ArchiveReaderTest::addToExistingLeavesArchiveAloneOnFailure()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString zipPath = dir.filePath(QStringLiteral("stable.zip"));
    QVERIFY(writeZip(zipPath));
    QFile before(zipPath);
    QVERIFY(before.open(QIODevice::ReadOnly));
    const QByteArray original = before.readAll();
    before.close();

    ArchiveWriteOptions options;
    options.addToExisting = true;
    QString error;
    QVERIFY(!ArchiveWriter::create(zipPath, {dir.filePath(QStringLiteral("does-not-exist.txt"))}, &error, options));
    QVERIFY(!error.isEmpty());

    QFile after(zipPath);
    QVERIFY(after.open(QIODevice::ReadOnly));
    QCOMPARE(after.readAll(), original);
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1); // no scratch file left
}

void ArchiveReaderTest::extractsPasswordProtectedZip()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString zipPath = dir.filePath(QStringLiteral("secret.zip"));

    archive *a = archive_write_new();
    archive_write_set_format_zip(a);
    if (archive_write_set_options(a, "zip:encryption=zipcrypt") != ARCHIVE_OK) {
        archive_write_free(a);
        QSKIP("This libarchive build cannot write encrypted ZIPs.");
    }
    archive_write_set_passphrase(a, "open sesame");
#ifdef _WIN32
    QCOMPARE(archive_write_open_filename_w(a, reinterpret_cast<const wchar_t *>(zipPath.utf16())), ARCHIVE_OK);
#else
    QCOMPARE(archive_write_open_filename(a, QFile::encodeName(zipPath).constData()), ARCHIVE_OK);
#endif
    const QByteArray content(5000, 's');
    archive_entry *entry = archive_entry_new();
    archive_entry_set_pathname_utf8(entry, "secret.txt");
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, content.size());
    QCOMPARE(archive_write_header(a, entry), ARCHIVE_OK);
    archive_write_data(a, content.constData(), static_cast<size_t>(content.size()));
    archive_entry_free(entry);
    QCOMPARE(archive_write_close(a), ARCHIVE_OK);
    archive_write_free(a);

    QVERIFY(ArchiveReader::hasEncryptedEntries(zipPath));
    QVERIFY(ArchiveReader::passwordWorks(zipPath, QStringLiteral("open sesame")));
    QVERIFY(!ArchiveReader::passwordWorks(zipPath, QStringLiteral("wrong")));

    // Without the password: an error, and no file left behind.
    QTemporaryDir out;
    QVERIFY(out.isValid());
    QStringList extracted;
    QString error;
    QVERIFY(!ArchiveReader::extract(zipPath, {QStringLiteral("secret.txt")}, out.path(), &extracted, &error));
    QVERIFY(error.contains(QStringLiteral("password")));
    QVERIFY(QDir(out.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());

    ArchiveExtractOptions options;
    options.password = QStringLiteral("open sesame");
    QVERIFY2(ArchiveReader::extract(zipPath, {QStringLiteral("secret.txt")}, out.path(), &extracted, &error, options),
             qPrintable(error));
    QFile file(out.filePath(QStringLiteral("secret.txt")));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), content);

    // An ordinary archive needs no password and never prompts.
    const QString plain = dir.filePath(QStringLiteral("plain.zip"));
    QVERIFY(writeZip(plain));
    QVERIFY(!ArchiveReader::hasEncryptedEntries(plain));
    QString password;
    QVERIFY(ArchiveReader::resolvePassword(plain, &password));
    QVERIFY(password.isEmpty());
}

QTEST_GUILESS_MAIN(ArchiveReaderTest)
#include "archivereadertest.moc"
