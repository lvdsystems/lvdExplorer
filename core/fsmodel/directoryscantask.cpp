#include "core/fsmodel/directoryscantask.h"

#include "core/ops/fsutil.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
constexpr int kBatchSize = 200;
}

QString fileAttributesText(const QFileInfo &info)
{
#ifdef Q_OS_WIN
    const DWORD attributes =
        GetFileAttributesW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(info.absoluteFilePath()).utf16()));
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return {};
    QString text;
    if (attributes & FILE_ATTRIBUTE_READONLY)
        text += QLatin1Char('R');
    if (attributes & FILE_ATTRIBUTE_HIDDEN)
        text += QLatin1Char('H');
    if (attributes & FILE_ATTRIBUTE_SYSTEM)
        text += QLatin1Char('S');
    if (attributes & FILE_ATTRIBUTE_ARCHIVE)
        text += QLatin1Char('A');
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
        text += QLatin1Char('L');
    return text;
#else
    const QFile::Permissions p = info.permissions();
    QString text;
    text += p.testFlag(QFile::ReadOwner) ? QLatin1Char('r') : QLatin1Char('-');
    text += p.testFlag(QFile::WriteOwner) ? QLatin1Char('w') : QLatin1Char('-');
    text += p.testFlag(QFile::ExeOwner) ? QLatin1Char('x') : QLatin1Char('-');
    text += p.testFlag(QFile::ReadGroup) ? QLatin1Char('r') : QLatin1Char('-');
    text += p.testFlag(QFile::WriteGroup) ? QLatin1Char('w') : QLatin1Char('-');
    text += p.testFlag(QFile::ExeGroup) ? QLatin1Char('x') : QLatin1Char('-');
    text += p.testFlag(QFile::ReadOther) ? QLatin1Char('r') : QLatin1Char('-');
    text += p.testFlag(QFile::WriteOther) ? QLatin1Char('w') : QLatin1Char('-');
    text += p.testFlag(QFile::ExeOther) ? QLatin1Char('x') : QLatin1Char('-');
    return text;
#endif
}

DirectoryScanTask::DirectoryScanTask(QString path, int generation, QSharedPointer<QAtomicInt> cancelled,
                                     bool showHidden)
    : m_path(std::move(path))
    , m_generation(generation)
    , m_cancelled(std::move(cancelled))
    , m_showHidden(showHidden)
{
    setAutoDelete(true);
}

void DirectoryScanTask::run()
{
    QVector<FileEntry> batch;
    batch.reserve(kBatchSize);

    QDirIterator it(m_path, m_showHidden ? FsUtil::kAllEntries : (QDir::AllEntries | QDir::NoDotAndDotDot));
    bool cancelled = false;

    while (it.hasNext()) {
        if (m_cancelled->loadRelaxed() != 0) {
            cancelled = true;
            break;
        }

        it.next();
        const QFileInfo info = it.fileInfo();

        FileEntry entry;
        entry.name = info.fileName();
        entry.absolutePath = info.absoluteFilePath();
        entry.isDir = info.isDir();
        entry.isSymLink = info.isSymLink();
        entry.isHidden = info.isHidden();
        entry.attributes = fileAttributesText(info);
        entry.size = entry.isDir ? -1 : info.size();
        entry.modified = info.lastModified();

        batch.append(std::move(entry));

        if (batch.size() >= kBatchSize) {
            emit batchReady(m_generation, batch);
            batch.clear();
            batch.reserve(kBatchSize);
        }
    }

    if (!cancelled && !batch.isEmpty())
        emit batchReady(m_generation, batch);

    emit finished(m_generation, cancelled);
}
