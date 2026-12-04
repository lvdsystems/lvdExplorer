#include "core/archive/archiveextractalltask.h"

#include "core/archive/archivereader.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>

#include <optional>

namespace {

// Runs on the GUI thread. nullopt means "cancel the extraction".
std::optional<ExistingFilePolicy> askExistingFilePolicy(int conflictCount, const QString &destDir)
{
    QMessageBox box(QApplication::activeWindow());
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(ArchiveExtractAllTask::tr("Files Already Exist"));
    box.setText(ArchiveExtractAllTask::tr("%n file(s) from the archive already exist in “%1”.", nullptr, conflictCount)
                    .arg(QDir::toNativeSeparators(destDir)));
    box.setInformativeText(ArchiveExtractAllTask::tr("What should happen to the existing files?"));
    QPushButton *overwriteButton = box.addButton(ArchiveExtractAllTask::tr("Overwrite"), QMessageBox::AcceptRole);
    QPushButton *skipButton = box.addButton(ArchiveExtractAllTask::tr("Skip"), QMessageBox::RejectRole);
    QPushButton *keepBothButton = box.addButton(ArchiveExtractAllTask::tr("Keep Both"), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(skipButton);
    box.exec();

    if (box.clickedButton() == overwriteButton)
        return ExistingFilePolicy::Overwrite;
    if (box.clickedButton() == skipButton)
        return ExistingFilePolicy::Skip;
    if (box.clickedButton() == keepBothButton)
        return ExistingFilePolicy::KeepBoth;
    return std::nullopt;
}

} // namespace

ArchiveExtractAllTask::ArchiveExtractAllTask(QString archivePath, QString destDir,
                                             QSharedPointer<QAtomicInt> cancelled, bool askOnConflict)
    : m_archivePath(std::move(archivePath))
    , m_destDir(std::move(destDir))
    , m_cancelled(cancelled ? std::move(cancelled) : QSharedPointer<QAtomicInt>::create(0))
    , m_askOnConflict(askOnConflict)
{
    setAutoDelete(true);
}

void ArchiveExtractAllTask::run()
{
    QVector<ArchiveEntry> all;
    QString error;
    if (!ArchiveReader::list(m_archivePath, &all, &error)) {
        emit finished({}, error);
        return;
    }

    // The "wanted" list extract() expects is top-level names only -- a
    // directory entry there pulls in everything nested under it via
    // prefix matching, same as a browsed-selection copy already relies on.
    QStringList topLevel;
    QSet<QString> seen;
    const QDir destination(m_destDir);
    qint64 totalBytes = 0;
    int fileCount = 0;
    int conflictCount = 0;
    for (const ArchiveEntry &entry : std::as_const(all)) {
        const QString top = entry.path.section(QLatin1Char('/'), 0, 0);
        if (!seen.contains(top)) {
            seen.insert(top);
            topLevel.append(top);
        }
        if (entry.isDir)
            continue;
        ++fileCount;
        totalBytes += entry.size;
        if (QFileInfo(destination.filePath(entry.path)).isFile())
            ++conflictCount;
    }

    ArchiveExtractOptions options;
    options.existing = ExistingFilePolicy::Skip;
    options.cancelled = m_cancelled.data();
    if (!ArchiveReader::resolvePassword(m_archivePath, &options.password)) {
        m_cancelled->storeRelaxed(1); // giving up at the prompt is a cancel, not an error
        emit finished({}, QString());
        return;
    }
    if (conflictCount > 0 && m_askOnConflict) {
        std::optional<ExistingFilePolicy> answer;
        QMetaObject::invokeMethod(
            qApp, [&] { return askExistingFilePolicy(conflictCount, m_destDir); }, Qt::BlockingQueuedConnection,
            &answer);
        if (!answer) {
            emit finished({}, QString());
            return;
        }
        options.existing = *answer;
    }

    qint64 bytesDone = 0;
    QElapsedTimer throttle;
    options.progress = [&](qint64 bytes, const QString &entryPath) {
        bytesDone += bytes;
        if (throttle.isValid() && throttle.elapsed() < 100)
            return;
        throttle.restart();
        emit progress(0, fileCount, entryPath.section(QLatin1Char('/'), -1));
        emit byteProgress(bytesDone, totalBytes);
    };

    // Guarantees destDir exists even for the edge case of a genuinely
    // empty archive, where extract() below would otherwise never create it.
    QDir().mkpath(m_destDir);

    QStringList extracted;
    if (!ArchiveReader::extract(m_archivePath, topLevel, m_destDir, &extracted, &error, options)) {
        emit finished({}, error);
        return;
    }

    QStringList resultPaths;
    resultPaths.reserve(topLevel.size());
    for (const QString &name : std::as_const(topLevel))
        resultPaths.append(destination.filePath(name));
    emit finished(resultPaths, QString());
}
