#pragma once

#include <QAtomicInt>
#include <QDateTime>
#include <QObject>
#include <QRunnable>
#include <QSharedPointer>
#include <QString>
#include <QVector>

struct FolderCompareOptions
{
    // Descend into folders that exist on both sides. A folder that exists
    // on one side only is always reported as a single entry.
    bool recursive = false;
    // Read files of equal size and compare them byte for byte, instead of
    // trusting size and modification time.
    bool compareContents = false;
};

// One name that exists in folder A, folder B, or both.
struct FolderCompareEntry
{
    // Relative to the compared folders, '/'-separated ("sub/file.txt" in a
    // recursive comparison).
    QString name;
    bool inA = false;
    bool inB = false;
    bool isDir = false;
    // A file on one side and a folder on the other.
    bool typeMismatch = false;
    qint64 sizeA = -1;
    qint64 sizeB = -1;
    QDateTime modifiedA;
    QDateTime modifiedB;
    // Set when the two files were actually read (compareContents).
    bool contentChecked = false;
    bool contentDiffers = false;

    bool onlyInA() const { return inA && !inB; }
    bool onlyInB() const { return inB && !inA; }
    bool differs() const
    {
        if (!inA || !inB)
            return false;
        if (typeMismatch)
            return true;
        if (isDir)
            return false; // a folder on both sides is the same folder; its contents are separate entries
        if (sizeA != sizeB)
            return true;
        if (contentChecked)
            return contentDiffers;
        // FAT stores times in 2-second steps; a copy to a USB stick must
        // not show up as different because of that.
        return qAbs(modifiedA.msecsTo(modifiedB)) > 2000;
    }
    bool newerInA() const { return inA && inB && modifiedA > modifiedB; }
    bool newerInB() const { return inA && inB && modifiedB > modifiedA; }
};

// Compares two folders by name, size and date (and optionally content).
// Hidden entries are included; directory links are not followed. Blocking:
// run it off the UI thread for anything but a small folder (see
// FolderCompareTask). Returns what it had found so far if cancelled.
QVector<FolderCompareEntry> compareFolders(const QString &folderA, const QString &folderB,
                                           const FolderCompareOptions &options = {},
                                           const QAtomicInt *cancelled = nullptr);

class FolderCompareTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    FolderCompareTask(QString folderA, QString folderB, FolderCompareOptions options,
                      QSharedPointer<QAtomicInt> cancelled);

    void run() override;

signals:
    void finished(QVector<FolderCompareEntry> entries, bool wasCancelled);

private:
    QString m_folderA;
    QString m_folderB;
    FolderCompareOptions m_options;
    QSharedPointer<QAtomicInt> m_cancelled;
};
