#pragma once

#include <QAtomicInt>
#include <QDateTime>
#include <QFileInfo>
#include <QObject>
#include <QRunnable>
#include <QSharedPointer>
#include <QString>
#include <QVector>

struct FileEntry
{
    QString name;
    QString absolutePath;
    qint64 size = -1;
    bool isDir = false;
    bool isSymLink = false;
    bool isHidden = false;
    // Short platform-style attribute text: "RHSA" letters on Windows, an
    // "rwxr-xr-x" permission string elsewhere. Empty inside archives.
    QString attributes;
    QDateTime modified;

    // Same listing-relevant content (everything but the folder size, which
    // is computed separately and must survive a rescan).
    bool sameListingAs(const FileEntry &other) const
    {
        return name == other.name && absolutePath == other.absolutePath && isDir == other.isDir
            && isSymLink == other.isSymLink && isHidden == other.isHidden && attributes == other.attributes
            && modified == other.modified && (isDir || size == other.size);
    }
};

// The attribute text for one entry; shared with the search results.
QString fileAttributesText(const QFileInfo &info);

// Enumerates one directory off the GUI thread and streams results back in
// batches. Cancellation is checked between entries so navigating away
// stops the scan promptly instead of finishing a wasted listing.
class DirectoryScanTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    // showHidden false leaves hidden and system entries out of the listing.
    DirectoryScanTask(QString path, int generation, QSharedPointer<QAtomicInt> cancelled, bool showHidden = true);

    void run() override;

signals:
    void batchReady(int generation, QVector<FileEntry> entries);
    void finished(int generation, bool wasCancelled);

private:
    QString m_path;
    int m_generation;
    QSharedPointer<QAtomicInt> m_cancelled;
    bool m_showHidden;
};
