#include "core/ops/opsengine.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

class OpsEngineTest : public QObject
{
    Q_OBJECT

private slots:
    void copiesFiles();
    void movesFiles();
    void deletesFilesToTrash();
    void rejectsDeleteFromReadOnlySource();
    void rejectsMoveInvolvingReadOnlyPane();
    void copyIntoSameFolderMakesNumberedSibling();
    void conflictingCopyOverwritesWhenUserChoosesOverwrite();
    void conflictingCopySkipsWhenUserChoosesSkip();
    void overwriteReplacesReadOnlyDestinationFile();
    void failedOverwriteCopyPreservesDestination();
    void failedOverwriteMovePreservesDestination();
    void copyIncludesHiddenFilesAndFolders();
    void copyThenDeleteMoveKeepsHiddenFiles();
    void moveMergesIntoExistingFolder();
    void fileOverFolderConflictFailsWithoutDeleting();
    void refusesToCopyFolderIntoItself();
    void copyIntoReadOnlyDestinationNeverOverwrites();
    void keepBothMakesNumberedCopy();
    void cancelledQueuedJobNeverRuns();
    void deletesPermanently();
    void verifiedCopyAndMoveSucceed();
    void pausedJobWaitsUntilResumed();
    void announcesJobsWithADescription();

private:
    void writeContent(const QString &path, const QByteArray &content);
};

namespace {
void touch(const QString &path)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
}

QByteArray readAll(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<unreadable>");
}

// Hidden the way the platform means it: a leading dot on Unix, the hidden
// attribute on Windows (where a leading dot alone hides nothing).
void makeHidden(const QString &path)
{
#ifdef Q_OS_WIN
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    QVERIFY(SetFileAttributesW(native.c_str(), GetFileAttributesW(native.c_str()) | FILE_ATTRIBUTE_HIDDEN));
#else
    Q_UNUSED(path);
#endif
}

// A source tree with a visible file, a hidden file, and a hidden folder
// holding a file -- the shape of a project folder with a ".git" in it.
void makeTreeWithHiddenEntries(const QString &root)
{
    QVERIFY(QDir().mkpath(root + QStringLiteral("/.git")));
    touch(root + QStringLiteral("/visible.txt"));
    touch(root + QStringLiteral("/.hidden.txt"));
    touch(root + QStringLiteral("/.git/config"));
    makeHidden(root + QStringLiteral("/.hidden.txt"));
    makeHidden(root + QStringLiteral("/.git"));
}

// FileOpTask's conflict prompt runs on the GUI thread via a blocking
// cross-thread call while the worker thread waits, so answering it here
// means finding the QMessageBox once it becomes the active modal widget
// and clicking a button on it -- there's no other hook to answer
// synchronously from the test. The poll timer is deliberately leaked
// (deleteLater after it fires); it self-stops after one match and the
// test process exits shortly after anyway.
void answerNextConflictDialog(QMessageBox::ButtonRole role, bool checkApplyToAll)
{
    auto *timer = new QTimer();
    timer->setInterval(10);
    QObject::connect(timer, &QTimer::timeout, [timer, role, checkApplyToAll]() {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
            return;
        if (checkApplyToAll) {
            if (QCheckBox *checkBox = box->checkBox())
                checkBox->setChecked(true);
        }
        const QList<QAbstractButton *> buttons = box->buttons();
        for (QAbstractButton *button : buttons) {
            if (box->buttonRole(button) == role) {
                timer->stop();
                timer->deleteLater();
                button->click();
                return;
            }
        }
    });
    timer->start();
}
} // namespace

void OpsEngineTest::copiesFiles()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("a.txt"));
    touch(source);

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    QString rejection;
    FileOpHandle *handle = OpsEngine::instance().submit(request, &rejection);
    QVERIFY(handle);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    QVERIFY(QFile::exists(QDir(dstDir.path()).filePath(QStringLiteral("a.txt"))));
    QVERIFY(QFile::exists(source)); // copy leaves the source intact
}

void OpsEngineTest::movesFiles()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("b.txt"));
    touch(source);

    FileOpRequest request;
    request.kind = FileOpKind::Move;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    QVERIFY(QFile::exists(QDir(dstDir.path()).filePath(QStringLiteral("b.txt"))));
    QVERIFY(!QFile::exists(source));
}

void OpsEngineTest::deletesFilesToTrash()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("c.txt"));
    touch(path);

    FileOpRequest request;
    request.kind = FileOpKind::Delete;
    request.sourcePaths = {path};

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    const QStringList failed = finishedSpy.first().at(1).toStringList();
    QVERIFY(failed.isEmpty());
    QVERIFY(!QFile::exists(path));
}

void OpsEngineTest::rejectsDeleteFromReadOnlySource()
{
    FileOpRequest request;
    request.kind = FileOpKind::Delete;
    request.sourcePaths = {QStringLiteral("/some/path.txt")};
    request.sourceReadOnly = true;

    QString rejection;
    FileOpHandle *handle = OpsEngine::instance().submit(request, &rejection);
    QVERIFY(!handle);
    QVERIFY(!rejection.isEmpty());
}

void OpsEngineTest::rejectsMoveInvolvingReadOnlyPane()
{
    FileOpRequest request;
    request.kind = FileOpKind::Move;
    request.sourcePaths = {QStringLiteral("/some/path.txt")};
    request.destDir = QStringLiteral("/some/dest");
    request.destReadOnly = true;

    QString rejection;
    FileOpHandle *handle = OpsEngine::instance().submit(request, &rejection);
    QVERIFY(!handle);
    QVERIFY(!rejection.isEmpty());
}

void OpsEngineTest::writeContent(const QString &path, const QByteArray &content)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(content);
}

void OpsEngineTest::copyIntoSameFolderMakesNumberedSibling()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString source = QDir(dir.path()).filePath(QStringLiteral("a.txt"));
    writeContent(source, QByteArrayLiteral("original"));

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dir.path(); // same folder the file already lives in

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    const QStringList failed = finishedSpy.first().at(1).toStringList();
    QVERIFY(failed.isEmpty());

    // The original must be untouched (never overwritten by copying it
    // onto itself), and a "a (1).txt" sibling must exist alongside it.
    const QString numbered = QDir(dir.path()).filePath(QStringLiteral("a (1).txt"));
    QVERIFY(QFile::exists(source));
    QVERIFY(QFile::exists(numbered));

    QFile originalFile(source);
    QVERIFY(originalFile.open(QIODevice::ReadOnly));
    QCOMPARE(originalFile.readAll(), QByteArrayLiteral("original"));
}

void OpsEngineTest::conflictingCopyOverwritesWhenUserChoosesOverwrite()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("a.txt"));
    const QString dest = QDir(dstDir.path()).filePath(QStringLiteral("a.txt"));
    writeContent(source, QByteArrayLiteral("new content"));
    writeContent(dest, QByteArrayLiteral("old content"));

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);

    answerNextConflictDialog(QMessageBox::AcceptRole, /*checkApplyToAll=*/false);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    const QStringList failed = finishedSpy.first().at(1).toStringList();
    QVERIFY(failed.isEmpty());

    QFile destFile(dest);
    QVERIFY(destFile.open(QIODevice::ReadOnly));
    QCOMPARE(destFile.readAll(), QByteArrayLiteral("new content"));
}

void OpsEngineTest::overwriteReplacesReadOnlyDestinationFile()
{
    // Regression test for "overwrite-all still fails for files already
    // present" (seen dragging from 7-Zip): an existing destination marked
    // read-only -- which Windows copies carry over from the source -- made
    // the remove-before-copy step fail silently and the copy failed too.
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("a.txt"));
    const QString dest = QDir(dstDir.path()).filePath(QStringLiteral("a.txt"));
    writeContent(source, QByteArrayLiteral("new content"));
    writeContent(dest, QByteArrayLiteral("old content"));
    QVERIFY(QFile::setPermissions(dest, QFile::ReadOwner | QFile::ReadUser));

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);

    answerNextConflictDialog(QMessageBox::AcceptRole, /*checkApplyToAll=*/false);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    const QStringList failed = finishedSpy.first().at(1).toStringList();
    QVERIFY(failed.isEmpty());

    QFile destFile(dest);
    QVERIFY(destFile.open(QIODevice::ReadOnly));
    QCOMPARE(destFile.readAll(), QByteArrayLiteral("new content"));
}

void OpsEngineTest::conflictingCopySkipsWhenUserChoosesSkip()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("a.txt"));
    const QString dest = QDir(dstDir.path()).filePath(QStringLiteral("a.txt"));
    writeContent(source, QByteArrayLiteral("new content"));
    writeContent(dest, QByteArrayLiteral("old content"));

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);

    answerNextConflictDialog(QMessageBox::RejectRole, /*checkApplyToAll=*/false);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    // Skipping is a deliberate user choice, not a failure -- it must not
    // show up in the "some items could not be processed" list.
    const QStringList failed = finishedSpy.first().at(1).toStringList();
    QVERIFY(failed.isEmpty());

    QFile destFile(dest);
    QVERIFY(destFile.open(QIODevice::ReadOnly));
    QCOMPARE(destFile.readAll(), QByteArrayLiteral("old content"));
}

void OpsEngineTest::failedOverwriteCopyPreservesDestination()
{
    // Regression test: overwriting an existing destination used to delete
    // it *before* attempting the replacement copy, so a copy failure for
    // any reason (full disk, permissions, an AV lock, ...) destroyed the
    // destination's original content for nothing. Here the source path is
    // never actually created, so the copy is guaranteed to fail -- the old
    // destination must still be exactly as it was.
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("a.txt")); // never created
    const QString dest = QDir(dstDir.path()).filePath(QStringLiteral("a.txt"));
    writeContent(dest, QByteArrayLiteral("old content"));

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);

    answerNextConflictDialog(QMessageBox::AcceptRole, /*checkApplyToAll=*/false);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    // The doomed-to-fail copy must be reported as failed...
    const QStringList failed = finishedSpy.first().at(1).toStringList();
    QCOMPARE(failed.size(), 1);
    QVERIFY(failed.first().startsWith(QStringLiteral("a.txt")));

    // ...but the pre-existing destination must survive untouched.
    QFile destFile(dest);
    QVERIFY(destFile.open(QIODevice::ReadOnly));
    QCOMPARE(destFile.readAll(), QByteArrayLiteral("old content"));
}

void OpsEngineTest::failedOverwriteMovePreservesDestination()
{
    // Same regression as failedOverwriteCopyPreservesDestination(), for a
    // Move (Cut + Paste): FileOpTask::moveOne() took the same
    // delete-then-recreate shortcut for an overwritten destination. A
    // never-created source guarantees the replacement fails.
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("a.txt")); // never created
    const QString dest = QDir(dstDir.path()).filePath(QStringLiteral("a.txt"));
    writeContent(dest, QByteArrayLiteral("old content"));

    FileOpRequest request;
    request.kind = FileOpKind::Move;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);

    answerNextConflictDialog(QMessageBox::AcceptRole, /*checkApplyToAll=*/false);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    const QStringList failed = finishedSpy.first().at(1).toStringList();
    QCOMPARE(failed.size(), 1);
    QVERIFY(failed.first().startsWith(QStringLiteral("a.txt")));

    QFile destFile(dest);
    QVERIFY(destFile.open(QIODevice::ReadOnly));
    QCOMPARE(destFile.readAll(), QByteArrayLiteral("old content"));
}

void OpsEngineTest::copyIncludesHiddenFilesAndFolders()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("project"));
    makeTreeWithHiddenEntries(source);

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));
    QVERIFY(finishedSpy.first().at(1).toStringList().isEmpty());

    const QString dest = QDir(dstDir.path()).filePath(QStringLiteral("project"));
    QVERIFY(QFile::exists(dest + QStringLiteral("/visible.txt")));
    QVERIFY(QFile::exists(dest + QStringLiteral("/.hidden.txt")));
    QVERIFY(QFile::exists(dest + QStringLiteral("/.git/config")));
}

void OpsEngineTest::copyThenDeleteMoveKeepsHiddenFiles()
{
    // Regression test for the worst bug the code review found: the
    // cross-volume half of a Move copied with a filter that skipped hidden
    // entries and then deleted the whole source, hidden entries included --
    // moving a project to another drive silently lost its ".git".
    // forceCopyThenDelete takes that same copy-then-delete path without
    // needing a second volume.
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("project"));
    makeTreeWithHiddenEntries(source);

    FileOpRequest request;
    request.kind = FileOpKind::Move;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();
    request.forceCopyThenDelete = true;

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(finishedSpy.first().at(1).toStringList(), QStringList());

    const QString dest = QDir(dstDir.path()).filePath(QStringLiteral("project"));
    QVERIFY(QFile::exists(dest + QStringLiteral("/visible.txt")));
    QVERIFY(QFile::exists(dest + QStringLiteral("/.hidden.txt")));
    QVERIFY(QFile::exists(dest + QStringLiteral("/.git/config")));
    QVERIFY(!QFileInfo::exists(source)); // and only then is the source gone
}

void OpsEngineTest::moveMergesIntoExistingFolder()
{
    // Regression test: "Overwrite" on a folder conflict during a Move used
    // to replace the destination folder wholesale, permanently deleting
    // whatever existed only there. It must merge, like a Copy does.
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("docs"));
    const QString dest = QDir(dstDir.path()).filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(source + QStringLiteral("/sub")));
    QVERIFY(QDir().mkpath(dest + QStringLiteral("/sub")));
    writeContent(source + QStringLiteral("/new.txt"), QByteArrayLiteral("new"));
    writeContent(source + QStringLiteral("/sub/nested.txt"), QByteArrayLiteral("nested"));
    writeContent(dest + QStringLiteral("/only-in-dest.txt"), QByteArrayLiteral("keep me"));
    writeContent(dest + QStringLiteral("/sub/also-only-in-dest.txt"), QByteArrayLiteral("keep me too"));

    FileOpRequest request;
    request.kind = FileOpKind::Move;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    answerNextConflictDialog(QMessageBox::AcceptRole, /*checkApplyToAll=*/false); // "Merge"
    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(finishedSpy.first().at(1).toStringList(), QStringList());

    QCOMPARE(readAll(dest + QStringLiteral("/only-in-dest.txt")), QByteArrayLiteral("keep me"));
    QCOMPARE(readAll(dest + QStringLiteral("/sub/also-only-in-dest.txt")), QByteArrayLiteral("keep me too"));
    QCOMPARE(readAll(dest + QStringLiteral("/new.txt")), QByteArrayLiteral("new"));
    QCOMPARE(readAll(dest + QStringLiteral("/sub/nested.txt")), QByteArrayLiteral("nested"));
    QVERIFY(!QFileInfo::exists(source)); // fully moved, so the emptied source folder is gone
}

void OpsEngineTest::fileOverFolderConflictFailsWithoutDeleting()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("thing"));
    const QString dest = QDir(dstDir.path()).filePath(QStringLiteral("thing"));
    writeContent(source, QByteArrayLiteral("a file"));
    QVERIFY(QDir().mkpath(dest));
    writeContent(dest + QStringLiteral("/inside.txt"), QByteArrayLiteral("folder content"));

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    QCOMPARE(finishedSpy.first().at(1).toStringList().size(), 1);
    QVERIFY(QFileInfo(dest).isDir());
    QCOMPARE(readAll(dest + QStringLiteral("/inside.txt")), QByteArrayLiteral("folder content"));
}

void OpsEngineTest::refusesToCopyFolderIntoItself()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString source = QDir(dir.path()).filePath(QStringLiteral("folder"));
    QVERIFY(QDir().mkpath(source + QStringLiteral("/sub")));
    touch(source + QStringLiteral("/file.txt"));

    for (const QString &destDir : {source, source + QStringLiteral("/sub")}) {
        for (const FileOpKind kind : {FileOpKind::Copy, FileOpKind::Move}) {
            FileOpRequest request;
            request.kind = kind;
            request.sourcePaths = {source};
            request.destDir = destDir;

            FileOpHandle *handle = OpsEngine::instance().submit(request);
            QVERIFY(handle);
            QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
            QVERIFY(finishedSpy.wait(5000));
            QCOMPARE(finishedSpy.first().at(1).toStringList().size(), 1);

            // Nothing was nested inside the folder, and nothing was lost.
            QVERIFY(!QFileInfo::exists(destDir + QStringLiteral("/folder")));
            QVERIFY(QFile::exists(source + QStringLiteral("/file.txt")));
        }
    }
}

void OpsEngineTest::copyIntoReadOnlyDestinationNeverOverwrites()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString existing = QDir(srcDir.path()).filePath(QStringLiteral("a.txt"));
    const QString fresh = QDir(srcDir.path()).filePath(QStringLiteral("b.txt"));
    writeContent(existing, QByteArrayLiteral("new content"));
    writeContent(fresh, QByteArrayLiteral("fresh"));
    writeContent(QDir(dstDir.path()).filePath(QStringLiteral("a.txt")), QByteArrayLiteral("old content"));

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {existing, fresh};
    request.destDir = dstDir.path();
    request.destReadOnly = true;

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    // No dialog is answered here on purpose: a read-only destination must
    // not even offer to overwrite.
    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));

    const QStringList failed = finishedSpy.first().at(1).toStringList();
    QCOMPARE(failed.size(), 1);
    QVERIFY(failed.first().startsWith(QStringLiteral("a.txt")));
    QCOMPARE(readAll(QDir(dstDir.path()).filePath(QStringLiteral("a.txt"))), QByteArrayLiteral("old content"));
    QCOMPARE(readAll(QDir(dstDir.path()).filePath(QStringLiteral("b.txt"))), QByteArrayLiteral("fresh"));
}

void OpsEngineTest::keepBothMakesNumberedCopy()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("a.txt"));
    writeContent(source, QByteArrayLiteral("new content"));
    writeContent(QDir(dstDir.path()).filePath(QStringLiteral("a.txt")), QByteArrayLiteral("old content"));

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    answerNextConflictDialog(QMessageBox::ActionRole, /*checkApplyToAll=*/false); // "Keep Both"
    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(finishedSpy.first().at(1).toStringList(), QStringList());

    QCOMPARE(readAll(QDir(dstDir.path()).filePath(QStringLiteral("a.txt"))), QByteArrayLiteral("old content"));
    QCOMPARE(readAll(QDir(dstDir.path()).filePath(QStringLiteral("a (1).txt"))), QByteArrayLiteral("new content"));
}

void OpsEngineTest::cancelledQueuedJobNeverRuns()
{
    // Regression test: Cancel used to stop whichever job was *running*,
    // not the job whose dialog the button belonged to. Each handle now
    // cancels its own job, and one cancelled while still queued must not
    // run at all.
    QTemporaryDir srcDir, dstDir1, dstDir2;
    QVERIFY(srcDir.isValid() && dstDir1.isValid() && dstDir2.isValid());
    const QString source = QDir(srcDir.path()).filePath(QStringLiteral("a.txt"));
    touch(source);

    FileOpRequest first;
    first.kind = FileOpKind::Copy;
    first.sourcePaths = {source};
    first.destDir = dstDir1.path();
    FileOpRequest second = first;
    second.destDir = dstDir2.path();

    FileOpHandle *firstHandle = OpsEngine::instance().submit(first);
    FileOpHandle *secondHandle = OpsEngine::instance().submit(second);
    QVERIFY(firstHandle && secondHandle);
    secondHandle->cancel();

    QSignalSpy firstSpy(firstHandle, &FileOpHandle::finished);
    QSignalSpy secondSpy(secondHandle, &FileOpHandle::finished);
    QVERIFY(secondSpy.wait(5000));
    QVERIFY(firstSpy.count() == 1 || firstSpy.wait(5000));

    QCOMPARE(firstSpy.first().at(0).toBool(), false);
    QCOMPARE(secondSpy.first().at(0).toBool(), true);
    QVERIFY(QFile::exists(QDir(dstDir1.path()).filePath(QStringLiteral("a.txt"))));
    QVERIFY(!QFile::exists(QDir(dstDir2.path()).filePath(QStringLiteral("a.txt"))));
    QTRY_VERIFY(!OpsEngine::instance().isBusy());
}

void OpsEngineTest::deletesPermanently()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = QDir(dir.path()).filePath(QStringLiteral("project"));
    makeTreeWithHiddenEntries(folder);

    FileOpRequest request;
    request.kind = FileOpKind::DeletePermanently;
    request.sourcePaths = {folder};

    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(finishedSpy.first().at(1).toStringList(), QStringList());
    QVERIFY(!QFileInfo::exists(folder));
}

void OpsEngineTest::verifiedCopyAndMoveSucceed()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    QVERIFY(QDir(srcDir.path()).mkdir(QStringLiteral("folder")));
    const QByteArray content(300000, 'v');
    writeContent(srcDir.path() + QStringLiteral("/folder/data.bin"), content);
    writeContent(srcDir.path() + QStringLiteral("/single.bin"), content);

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.verify = true;
    request.sourcePaths = {srcDir.path() + QStringLiteral("/folder"), srcDir.path() + QStringLiteral("/single.bin")};
    request.destDir = dstDir.path();
    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    QSignalSpy copySpy(handle, &FileOpHandle::finished);
    QVERIFY(copySpy.wait(10000));
    QVERIFY(copySpy.first().at(1).toStringList().isEmpty());
    QCOMPARE(readAll(dstDir.path() + QStringLiteral("/folder/data.bin")), content);
    QCOMPARE(readAll(dstDir.path() + QStringLiteral("/single.bin")), content);

    // A verified copy-then-delete move: the source goes only after the
    // read-back matched.
    QTemporaryDir moveDst;
    QVERIFY(moveDst.isValid());
    request.kind = FileOpKind::Move;
    request.forceCopyThenDelete = true;
    request.destDir = moveDst.path();
    handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    QSignalSpy moveSpy(handle, &FileOpHandle::finished);
    QVERIFY(moveSpy.wait(10000));
    QVERIFY(moveSpy.first().at(1).toStringList().isEmpty());
    QCOMPARE(readAll(moveDst.path() + QStringLiteral("/folder/data.bin")), content);
    QVERIFY(!QFileInfo::exists(srcDir.path() + QStringLiteral("/folder")));
    QVERIFY(!QFileInfo::exists(srcDir.path() + QStringLiteral("/single.bin")));
}

void OpsEngineTest::pausedJobWaitsUntilResumed()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = srcDir.path() + QStringLiteral("/a.txt");
    touch(source);

    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();
    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    QSignalSpy pausedSpy(handle, &FileOpHandle::pausedChanged);
    handle->setPaused(true); // before its worker thread gets anywhere
    QCOMPARE(pausedSpy.count(), 1);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(!finishedSpy.wait(400));
    QVERIFY(!QFile::exists(dstDir.path() + QStringLiteral("/a.txt")));

    handle->setPaused(false);
    QVERIFY(finishedSpy.wait(5000));
    QVERIFY(QFile::exists(dstDir.path() + QStringLiteral("/a.txt")));

    // A paused job can still be cancelled.
    handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    handle->setPaused(true);
    QSignalSpy cancelSpy(handle, &FileOpHandle::finished);
    handle->cancel();
    QVERIFY(cancelSpy.wait(5000));
    QCOMPARE(cancelSpy.first().at(0).toBool(), true);
}

void OpsEngineTest::announcesJobsWithADescription()
{
    QTemporaryDir srcDir, dstDir;
    QVERIFY(srcDir.isValid() && dstDir.isValid());
    const QString source = srcDir.path() + QStringLiteral("/a.txt");
    touch(source);

    QSignalSpy addedSpy(&OpsEngine::instance(), &OpsEngine::jobAdded);
    FileOpRequest request;
    request.kind = FileOpKind::Copy;
    request.sourcePaths = {source};
    request.destDir = dstDir.path();
    FileOpHandle *handle = OpsEngine::instance().submit(request);
    QVERIFY(handle);
    QCOMPARE(addedSpy.count(), 1);
    QVERIFY(addedSpy.first().at(1).toString().contains(QDir::toNativeSeparators(dstDir.path())));
    QCOMPARE(addedSpy.first().at(2).toBool(), true);

    QSignalSpy finishedSpy(handle, &FileOpHandle::finished);
    QVERIFY(finishedSpy.wait(5000));
}

QTEST_MAIN(OpsEngineTest)
#include "opsenginetest.moc"
