#pragma once

#include <QAbstractTableModel>
#include <QAtomicInt>
#include <QFileIconProvider>
#include <QRegularExpression>
#include <QSharedPointer>
#include <QVector>

#include "core/fsmodel/directoryscantask.h"

class QFileSystemWatcher;
class QTimer;

// Flat (non-recursive) listing of a single directory's contents, backed by
// an async DirectoryScanTask so navigation never blocks the UI thread.
// Deliberately a QAbstractTableModel rather than a full tree: each pane
// shows one directory level at a time, matching Explorer/Q-Dir's
// right-hand detail view.
//
// Also implements the instant per-pane filter box: when
// no filter is active, rows map 1:1 onto m_entries and streaming/sorting
// behave exactly as before (fast incremental insert). A non-empty filter
// switches to a visible-row index (m_visibleRows) and falls back to full
// model resets for mutations -- correctness over smoothness in that case,
// since it's a much less common path than plain browsing.
//
// Also watches the current directory (and, below kMaxWatchedEntries, each
// entry inside it) with a QFileSystemWatcher, so changes made by *other*
// tools/processes -- a file added or removed, or an existing file's size
// or modified date changing in place -- rescan automatically instead of
// only ever updating on an explicit Refresh.
class FileSystemModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { NameColumn = 0, SizeColumn, TypeColumn, ModifiedColumn, AttributesColumn, ColumnCount };
    // Wildcard: "*"/"?" matched against the whole file name, same as
    // SearchOptions::Mode::Wildcard.
    enum class FilterMode { Substring, Regex, Wildcard };

    explicit FileSystemModel(QObject *parent = nullptr);

    void setRootPath(const QString &path);
    QString rootPath() const { return m_rootPath; }
    // Rescans the current folder and applies only the differences (rows
    // removed, added, changed) instead of resetting the model, so the
    // view keeps its scroll position and selection. With a filter active
    // it still resets -- see the class comment.
    void refresh();

    // Whether hidden and system entries are listed at all. Display only.
    void setShowHidden(bool show);
    bool showHidden() const { return m_showHidden; }
    bool isHidden(const QModelIndex &index) const;

    // While an inline rename is open, a watcher-triggered rescan would reset
    // the view and tear the editor down mid-edit, so it's held until resumed.
    void setAutoRefreshSuspended(bool suspended);

    // Backstop enforcement for §10: FilePane's own read-only checkbox
    // already declines to *start* an inline rename, but QTreeView's
    // SelectedClicked edit trigger can reach setData() without going
    // through that path (clicking an already-selected item's name). This
    // is the one place that can't be bypassed.
    void setReadOnly(bool readOnly) { m_readOnly = readOnly; }
    bool isReadOnly() const { return m_readOnly; }

    void setFilterText(const QString &text);
    void setFilterMode(FilterMode mode);
    QString filterText() const { return m_filterText; }
    // Non-empty when the filter is a regular expression that doesn't
    // compile (nothing matches then); the text is the parser's message.
    QString filterError() const;
    FilterMode filterMode() const { return m_filterMode; }

    // Off by default: walking every subfolder is real disk I/O that a
    // plain directory listing doesn't need to pay for. When on, each
    // folder's total recursive size streams in from its own background
    // FolderSizeTask (see startFolderSizeTasks()) and the Size column
    // becomes sortable for folders too.
    void setCalculateFolderSizes(bool enabled);
    bool calculateFolderSizes() const { return m_calculateFolderSizes; }

    QString filePath(const QModelIndex &index) const;
    bool isDir(const QModelIndex &index) const;
    qint64 sizeOf(const QModelIndex &index) const; // -1 for directories or an invalid index

    bool removeEntry(const QString &absolutePath);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    void sort(int column, Qt::SortOrder order) override;

signals:
    // Fires before the reset that every scan begins with, while the view
    // still knows its selection.
    void scanAboutToStart();
    void scanStarted();
    void scanFinished(int fileCount, int dirCount);
    void errorOccurred(const QString &message);
    // An inline rename went through (for the undo history).
    void entryRenamed(const QString &oldPath, const QString &newPath);

private slots:
    void handleBatchReady(int generation, QVector<FileEntry> entries);
    void handleScanFinished(int generation, bool wasCancelled);
    void scheduleAutoRefresh();
    void onAutoRefreshTimeout();
    void handleFolderSizeReady(int generation, QString folderPath, qint64 size);

private:
    void startScan(bool incremental);
    void applyIncrementalScan();
    void applySort();
    bool hasActiveFilter() const { return !m_filterText.isEmpty(); }
    bool passesFilter(const FileEntry &entry) const;
    void updateFilterRegex();
    void rebuildVisibleRows();
    int actualIndexForRow(int row) const;
    const FileEntry *entryForRow(int row) const;
    void watchRootDirectory();
    void syncWatchedEntries();
    void startFolderSizeTasks();

    static bool rawLessThan(const FileEntry &a, const FileEntry &b, int column);

    QString m_rootPath;
    QVector<FileEntry> m_entries;
    QVector<int> m_visibleRows; // m_entries indices that pass the active filter
    int m_generation = 0;
    QSharedPointer<QAtomicInt> m_cancelFlag;
    int m_sortColumn = NameColumn;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
    QFileIconProvider m_iconProvider;
    QFileSystemWatcher *m_watcher = nullptr;
    QTimer *m_refreshDebounce = nullptr;
    bool m_autoRefreshSuspended = false;
    bool m_autoRefreshPending = false;

    QString m_filterText;
    FilterMode m_filterMode = FilterMode::Substring;
    QRegularExpression m_filterRegex;
    bool m_readOnly = false;
    bool m_showHidden = false;

    // A refresh collects the rescan here instead of streaming it into
    // m_entries; the differences are applied in one go when it finishes.
    bool m_incrementalScan = false;
    QVector<FileEntry> m_incomingEntries;

    bool m_calculateFolderSizes = false;
    int m_folderSizeGeneration = 0;
    QSharedPointer<QAtomicInt> m_folderSizeCancelFlag;
};
