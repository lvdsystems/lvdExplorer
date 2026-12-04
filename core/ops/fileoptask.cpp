#include "core/ops/fileoptask.h"

#include "core/ops/fsutil.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QStorageInfo>
#include <QThread>

namespace {

constexpr int kProgressIntervalMs = 100;

QString describe(const QFileInfo &info)
{
    const QLocale locale = QLocale::system();
    const QString date = locale.toString(info.lastModified(), QLocale::ShortFormat);
    if (info.isDir())
        return date;
    return QStringLiteral("%1, %2").arg(locale.formattedDataSize(info.size()), date);
}

// Runs on the GUI thread (see FileOpTask::resolveConflict()).
FileOpTask::ConflictAnswer showConflictDialog(const QString &sourcePath, const QString &destPath, bool folders)
{
    const QFileInfo sourceInfo(sourcePath);
    const QFileInfo destInfo(destPath);

    QMessageBox box(QApplication::activeWindow());
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(folders ? FileOpTask::tr("Folder Already Exists") : FileOpTask::tr("File Already Exists"));
    box.setText(FileOpTask::tr("“%1” already exists in the destination folder.").arg(destInfo.fileName()));
    box.setInformativeText(
        (folders ? FileOpTask::tr("Merge the two folders? Files that exist in both will be asked about one by one.")
                 : FileOpTask::tr("Do you want to overwrite it?"))
        + QStringLiteral("\n\n")
        + FileOpTask::tr("Existing: %1\nIncoming: %2").arg(describe(destInfo), describe(sourceInfo)));

    auto *applyToAllBox = new QCheckBox(FileOpTask::tr("Apply to all remaining conflicts"), &box);
    box.setCheckBox(applyToAllBox);

    QPushButton *overwriteButton =
        box.addButton(folders ? FileOpTask::tr("Merge") : FileOpTask::tr("Overwrite"), QMessageBox::AcceptRole);
    QPushButton *skipButton = box.addButton(FileOpTask::tr("Skip"), QMessageBox::RejectRole);
    QPushButton *keepBothButton = box.addButton(FileOpTask::tr("Keep Both"), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(skipButton);
    box.exec();

    FileOpTask::ConflictAnswer answer;
    answer.applyToAll = applyToAllBox->isChecked();
    if (box.clickedButton() == overwriteButton)
        answer.choice = FileOpTask::ConflictChoice::Overwrite;
    else if (box.clickedButton() == skipButton)
        answer.choice = FileOpTask::ConflictChoice::Skip;
    else if (box.clickedButton() == keepBothButton)
        answer.choice = FileOpTask::ConflictChoice::KeepBoth;
    else
        answer.choice = FileOpTask::ConflictChoice::Cancel;
    return answer;
}

bool samePath(const QString &a, const QString &b)
{
    return FsUtil::sameFileName(QDir::cleanPath(a), QDir::cleanPath(b));
}

} // namespace

FileOpTask::FileOpTask(FileOpRequest request, QSharedPointer<QAtomicInt> cancelled,
                       QSharedPointer<QAtomicInt> paused)
    : m_request(std::move(request))
    , m_cancelled(std::move(cancelled))
    , m_paused(std::move(paused))
{
    setAutoDelete(true);
}

void FileOpTask::waitWhilePaused() const
{
    while (m_paused && m_paused->loadRelaxed() != 0 && !cancelled())
        QThread::msleep(40);
}

FileOpTask::Outcome FileOpTask::fail(const QString &reason)
{
    if (m_failureReason.isEmpty())
        m_failureReason = reason;
    return Outcome::Failed;
}

void FileOpTask::noteCurrentItem(const QString &name)
{
    // The label is cheap to update but a tree of small files would flood
    // the GUI thread's event queue; the same throttle as the byte counter.
    if (m_progressThrottle.isValid() && m_progressThrottle.elapsed() < kProgressIntervalMs)
        return;
    m_progressThrottle.restart();
    emit progress(m_itemsDone, m_itemsTotal, name);
    emit byteProgress(m_bytesDone, m_bytesTotal);
}

void FileOpTask::addBytes(qint64 bytes)
{
    // Called between the chunks of a file, so a pause takes hold inside a
    // large file too, not only between files.
    waitWhilePaused();
    m_bytesDone += bytes;
    emitByteProgress(false);
}

void FileOpTask::emitByteProgress(bool force)
{
    if (!force && m_progressThrottle.isValid() && m_progressThrottle.elapsed() < kProgressIntervalMs)
        return;
    m_progressThrottle.restart();
    emit byteProgress(m_bytesDone, m_bytesTotal);
}

FileOpTask::ConflictChoice FileOpTask::resolveConflict(const QString &sourcePath, const QString &destPath,
                                                       bool folders)
{
    std::optional<ConflictChoice> &forAll = folders ? m_folderConflictForAll : m_fileConflictForAll;
    if (forAll)
        return *forAll;

    // This runs on a QThreadPool worker thread, but the dialog has to show
    // on the GUI thread: BlockingQueuedConnection posts the call there and
    // blocks this thread until the user answers.
    ConflictAnswer answer;
    QMetaObject::invokeMethod(
        qApp, [&] { return showConflictDialog(sourcePath, destPath, folders); }, Qt::BlockingQueuedConnection,
        &answer);

    if (answer.applyToAll && answer.choice != ConflictChoice::Cancel) {
        forAll = answer.choice;
        // "Overwrite all" on a file also settles folder merges, and the
        // other way around a merge-all still asks about files: merging is
        // harmless, overwriting is not.
        if (!folders && answer.choice == ConflictChoice::Overwrite && !m_folderConflictForAll)
            m_folderConflictForAll = ConflictChoice::Overwrite;
    }
    return answer.choice;
}

bool FileOpTask::copyOneFile(const QString &sourcePath, const QString &destPath)
{
    const QString name = QFileInfo(sourcePath).fileName();
    noteCurrentItem(name);
    QString error;
    if (FsUtil::copyFile(sourcePath, destPath, m_cancelled.data(), [this](qint64 bytes) { addBytes(bytes); },
                         &error)) {
        if (!m_request.verify || QFileInfo(sourcePath).isSymbolicLink())
            return true;
        // Both sides are read back in full. Every caller treats a false
        // return as "not copied", so a Move keeps its original.
        emit progress(m_itemsDone, m_itemsTotal, tr("Verifying %1").arg(name));
        if (FsUtil::sameContent(sourcePath, destPath, m_cancelled.data()))
            return true;
        FsUtil::removeFile(destPath);
        if (!cancelled())
            fail(tr("the copy did not match the original when read back; the copy was removed"));
        return false;
    }
    if (!cancelled())
        fail(error.isEmpty() ? tr("could not be copied") : error);
    return false;
}

// Copies a tree to a destination that does not exist yet. Keeps going past
// individual failures so one unreadable file doesn't abandon the rest.
FileOpTask::Outcome FileOpTask::copyTree(const QString &sourcePath, const QString &destPath)
{
    waitWhilePaused();
    if (cancelled())
        return Outcome::Cancelled;

    const QFileInfo sourceInfo(sourcePath);
    if (FsUtil::isDirectoryLink(sourceInfo)) {
        if (FsUtil::copyLink(sourcePath, destPath))
            return Outcome::Done;
        return fail(tr("contains a link to a folder (“%1”), which is not copied").arg(sourceInfo.fileName()));
    }
    if (!sourceInfo.isDir()) {
        if (copyOneFile(sourcePath, destPath))
            return Outcome::Done;
        return cancelled() ? Outcome::Cancelled : Outcome::Failed;
    }

    if (!QDir().mkdir(destPath))
        return fail(tr("could not create the folder “%1”").arg(QFileInfo(destPath).fileName()));

    Outcome result = Outcome::Done;
    const QStringList entries = QDir(sourcePath).entryList(FsUtil::kAllEntries);
    for (const QString &entry : entries) {
        const Outcome child = copyTree(sourcePath + QLatin1Char('/') + entry, destPath + QLatin1Char('/') + entry);
        if (child == Outcome::Cancelled)
            return Outcome::Cancelled;
        if (child == Outcome::Failed)
            result = Outcome::Failed;
    }
    return result;
}

// The cross-volume half of a Move for a folder with nothing at the
// destination yet: copy, verify, and only then delete the source. Anything
// short of a verified complete copy leaves the source untouched and removes
// the partial copy, so the user is back where they started.
FileOpTask::Outcome FileOpTask::moveFreshDirectoryByCopy(const QString &sourcePath, const QString &destPath)
{
    const Outcome copied = copyTree(sourcePath, destPath);
    if (copied != Outcome::Done) {
        FsUtil::removeDebris(destPath);
        return copied;
    }

    FsUtil::TreeStats sourceStats;
    FsUtil::TreeStats destStats;
    if (!FsUtil::measureTree(sourcePath, &sourceStats, m_cancelled.data())
        || !FsUtil::measureTree(destPath, &destStats, m_cancelled.data())) {
        FsUtil::removeDebris(destPath);
        return Outcome::Cancelled;
    }
    if (sourceStats != destStats) {
        FsUtil::removeDebris(destPath);
        return fail(tr("the copy did not match the original (%1 of %2 files); the original was kept")
                        .arg(destStats.files)
                        .arg(sourceStats.files));
    }

    if (!FsUtil::removeTree(sourcePath))
        return fail(tr("was copied, but the original could not be removed completely"));
    return Outcome::Done;
}

FileOpTask::Outcome FileOpTask::transferLink(const QString &sourcePath, const QString &destPath)
{
    if (QFileInfo::exists(destPath) || QFileInfo(destPath).isSymLink())
        return fail(tr("an item named “%1” already exists there").arg(QFileInfo(destPath).fileName()));

    if (isMove() && !m_request.forceCopyThenDelete && QDir().rename(sourcePath, destPath))
        return Outcome::Done;
    if (!FsUtil::copyLink(sourcePath, destPath))
        return fail(tr("is a link to a folder, which is not copied"));
    if (isMove() && !FsUtil::removeTree(sourcePath))
        return fail(tr("was copied, but the original could not be removed"));
    return Outcome::Done;
}

FileOpTask::Outcome FileOpTask::transferFile(const QString &sourcePath, const QString &destPath, bool overwrite)
{
    QDir dir;

    if (!overwrite) {
        if (isMove()) {
            if (!m_request.forceCopyThenDelete && dir.rename(sourcePath, destPath))
                return Outcome::Done;
            // rename() fails across volumes: copy, check, then delete.
            if (!copyOneFile(sourcePath, destPath))
                return cancelled() ? Outcome::Cancelled : Outcome::Failed;
            const QFileInfo sourceInfo(sourcePath);
            if (!sourceInfo.isSymbolicLink() && QFileInfo(destPath).size() != sourceInfo.size()) {
                FsUtil::removeFile(destPath);
                return fail(tr("the copy did not match the original; the original was kept"));
            }
            if (!FsUtil::removeFile(sourcePath))
                return fail(tr("was copied, but the original could not be removed"));
            return Outcome::Done;
        }
        if (copyOneFile(sourcePath, destPath))
            return Outcome::Done;
        return cancelled() ? Outcome::Cancelled : Outcome::Failed;
    }

    // Replacing an existing file: build the replacement at a scratch path
    // next to it and only swap it in once it is complete, so the existing
    // file survives any failure on the way.
    const QString tempDest = FsUtil::temporarySiblingPath(destPath);
    const bool renamedSource = isMove() && !m_request.forceCopyThenDelete && dir.rename(sourcePath, tempDest);
    if (!renamedSource && !copyOneFile(sourcePath, tempDest)) {
        FsUtil::removeDebris(tempDest);
        return cancelled() ? Outcome::Cancelled : Outcome::Failed;
    }

    if (!FsUtil::replaceWithBackup(destPath, tempDest)) {
        if (renamedSource)
            dir.rename(tempDest, sourcePath); // put it back where it came from
        else
            FsUtil::removeDebris(tempDest);
        return fail(tr("the existing file could not be replaced"));
    }

    if (isMove() && !renamedSource && !FsUtil::removeFile(sourcePath))
        return fail(tr("was copied, but the original could not be removed"));
    return Outcome::Done;
}

FileOpTask::Outcome FileOpTask::transferDirectory(const QString &sourcePath, const QString &destPath)
{
    const bool destExists = QFileInfo::exists(destPath);

    if (!destExists && isMove()) {
        if (!m_request.forceCopyThenDelete && QDir().rename(sourcePath, destPath))
            return Outcome::Done;
        return moveFreshDirectoryByCopy(sourcePath, destPath);
    }

    if (!destExists) {
        const Outcome copied = copyTree(sourcePath, destPath);
        // A cancelled copy is undone; a copy with failures is left in place
        // so the user keeps what did get through (the item is reported).
        if (copied == Outcome::Cancelled)
            FsUtil::removeDebris(destPath);
        return copied;
    }

    // Merge into the existing folder, child by child. Nested folders merge
    // without asking again; nested files go through the conflict prompt.
    Outcome result = Outcome::Done;
    bool anySkipped = false;
    const QStringList entries = QDir(sourcePath).entryList(FsUtil::kAllEntries);
    for (const QString &entry : entries) {
        const Outcome child =
            transfer(sourcePath + QLatin1Char('/') + entry, destPath + QLatin1Char('/') + entry, /*topLevel=*/false);
        if (child == Outcome::Cancelled)
            return Outcome::Cancelled;
        if (child == Outcome::Failed)
            result = Outcome::Failed;
        if (child == Outcome::Skipped)
            anySkipped = true;
    }

    // A moved folder disappears from the source only once it is empty --
    // skipped or failed children stay exactly where they were.
    if (isMove() && result == Outcome::Done && !anySkipped && !QDir().rmdir(sourcePath))
        return fail(tr("was moved, but the emptied original folder could not be removed"));
    return result;
}

FileOpTask::Outcome FileOpTask::transfer(const QString &sourcePath, const QString &destPathIn, bool topLevel)
{
    waitWhilePaused();
    if (cancelled())
        return Outcome::Cancelled;

    QString destPath = destPathIn;
    const QFileInfo sourceInfo(sourcePath);

    if (FsUtil::isDirectoryLink(sourceInfo))
        return transferLink(sourcePath, destPath);

    const bool sourceIsDir = sourceInfo.isDir();
    const QFileInfo destInfo(destPath);
    bool overwrite = false;

    if (destInfo.exists() || destInfo.isSymLink()) {
        const bool destIsDir = destInfo.isDir() && !FsUtil::isDirectoryLink(destInfo);
        if (sourceIsDir != destIsDir || FsUtil::isDirectoryLink(destInfo)) {
            // Never resolved by deleting either side: replacing a whole
            // folder with a file (or the reverse) is not what "overwrite"
            // means to anyone.
            return fail(sourceIsDir ? tr("a file with the same name already exists there")
                                    : tr("a folder with the same name already exists there"));
        }

        const bool askAboutFolder = sourceIsDir && topLevel;
        if (!sourceIsDir || askAboutFolder) {
            if (!sourceIsDir && m_request.destReadOnly)
                return fail(tr("already exists, and the destination pane is read-only"));

            switch (resolveConflict(sourcePath, destPath, sourceIsDir)) {
            case ConflictChoice::Overwrite:
                overwrite = true;
                break;
            case ConflictChoice::Skip:
                return Outcome::Skipped;
            case ConflictChoice::KeepBoth:
                destPath = FsUtil::uniqueNumberedPath(destPath);
                break;
            case ConflictChoice::Cancel:
                m_cancelled->storeRelaxed(1);
                return Outcome::Cancelled;
            }
        }
    }

    if (topLevel) {
        m_topLevelDest = destPath;
        m_topLevelFresh = !QFileInfo::exists(destPath);
    }
    return sourceIsDir ? transferDirectory(sourcePath, destPath) : transferFile(sourcePath, destPath, overwrite);
}

void FileOpTask::run()
{
    m_itemsTotal = m_request.sourcePaths.size();
    QStringList failed;
    QStringList undoSources;
    QStringList undoDests;
    bool wasCancelled = false;
    const bool isTransfer = m_request.kind == FileOpKind::Copy || m_request.kind == FileOpKind::Move;

    // Byte totals up front, so the bar moves during one huge file or folder
    // instead of sitting at "0 of 1". Skipped where it would only cost
    // time: deletes, and moves within one volume (a rename, instant
    // whatever the size).
    QVector<qint64> bytesThroughItem;
    if (isTransfer && !m_request.sourcePaths.isEmpty()) {
        const bool sameVolume = isMove() && !m_request.forceCopyThenDelete
            && QStorageInfo(m_request.sourcePaths.first()).rootPath() == QStorageInfo(m_request.destDir).rootPath();
        if (!sameVolume) {
            emit progress(0, m_itemsTotal, tr("Calculating size…"));
            FsUtil::TreeStats stats;
            for (const QString &sourcePath : std::as_const(m_request.sourcePaths)) {
                if (!FsUtil::measureTree(sourcePath, &stats, m_cancelled.data())) {
                    wasCancelled = true;
                    break;
                }
                bytesThroughItem.append(stats.bytes);
            }
            m_bytesTotal = stats.bytes;
        }
    }

    for (int i = 0; i < m_request.sourcePaths.size() && !wasCancelled; ++i) {
        waitWhilePaused();
        if (cancelled()) {
            wasCancelled = true;
            break;
        }

        const QString sourcePath = m_request.sourcePaths.at(i);
        const QString fileName = QFileInfo(sourcePath).fileName();
        m_failureReason.clear();
        m_topLevelDest.clear();
        m_topLevelFresh = false;
        emit progress(m_itemsDone, m_itemsTotal, fileName);

        Outcome outcome = Outcome::Done;
        switch (m_request.kind) {
        case FileOpKind::Delete:
            if (!QFile::moveToTrash(sourcePath))
                outcome = Outcome::Failed; // bare name: the caller offers a permanent delete for these
            break;
        case FileOpKind::DeletePermanently:
            if (!FsUtil::removeTree(sourcePath))
                outcome = fail(tr("could not be deleted completely"));
            break;
        case FileOpKind::Copy:
        case FileOpKind::Move: {
            QString destPath = QDir(m_request.destDir).filePath(fileName);
            const QFileInfo sourceInfo(sourcePath);
            if (samePath(sourcePath, destPath)) {
                // Pasting into the folder it came from: a Move is a no-op,
                // a Copy makes an auto-numbered sibling ("name (1)") rather
                // than ever touching the source itself.
                if (m_request.kind == FileOpKind::Copy)
                    outcome = transfer(sourcePath, FsUtil::uniqueNumberedPath(destPath), /*topLevel=*/true);
            } else if (sourceInfo.isDir() && !FsUtil::isDirectoryLink(sourceInfo)
                       && FsUtil::isSameOrInside(m_request.destDir, sourcePath)) {
                outcome = fail(isMove() ? tr("a folder cannot be moved into itself")
                                        : tr("a folder cannot be copied into itself"));
            } else {
                outcome = transfer(sourcePath, destPath, /*topLevel=*/true);
            }
            break;
        }
        }

        if (outcome == Outcome::Cancelled || cancelled()) {
            wasCancelled = true;
            break;
        }
        if (outcome == Outcome::Done && isTransfer && m_topLevelFresh && !m_topLevelDest.isEmpty()) {
            undoSources.append(sourcePath);
            undoDests.append(m_topLevelDest);
        }
        if (outcome == Outcome::Failed) {
            failed.append(m_failureReason.isEmpty() ? fileName
                                                    : QStringLiteral("%1: %2").arg(fileName, m_failureReason));
        }

        ++m_itemsDone;
        if (i < bytesThroughItem.size())
            m_bytesDone = qMax(m_bytesDone, bytesThroughItem.at(i)); // renamed/skipped items count as done
        emit progress(m_itemsDone, m_itemsTotal, fileName);
        emitByteProgress(true);
    }

    emit transferred(undoSources, undoDests);
    emit finished(wasCancelled, failed);
}
