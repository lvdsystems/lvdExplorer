#pragma once

#include "core/search/duplicatefinder.h"

#include <QAtomicInt>
#include <QDialog>
#include <QSharedPointer>

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

// Finds files with identical content under a folder and lets the user send
// the surplus copies to the Trash. Two rules it never bends: nothing is
// ticked for deletion unless the user (or "Tick All but One") ticks it, and
// a group can never lose its last copy.
class DuplicatesDialog : public QDialog
{
    Q_OBJECT

public:
    explicit DuplicatesDialog(const QString &folder, QWidget *parent = nullptr);
    ~DuplicatesDialog() override;

signals:
    // Double-click on a file: show it in the active pane.
    void showInPaneRequested(const QString &folderPath, const QString &filePath);

private:
    void browse();
    void startOrStop();
    void handleFinished(int generation, const QVector<DuplicateGroup> &groups, bool wasCancelled);
    void tickAllButOne();
    void untickAll();
    void deleteTicked();
    void pruneMissing();
    void updateSummary();
    void setRunning(bool running);

    QLineEdit *m_folderEdit = nullptr;
    QCheckBox *m_recursiveCheck = nullptr;
    QPushButton *m_findButton = nullptr;
    QProgressBar *m_progressBar = nullptr;
    QLabel *m_statusLabel = nullptr;
    QTreeWidget *m_tree = nullptr;
    QPushButton *m_tickButton = nullptr;
    QPushButton *m_untickButton = nullptr;
    QPushButton *m_deleteButton = nullptr;

    QSharedPointer<QAtomicInt> m_cancelled;
    int m_generation = 0;
    bool m_running = false;
    bool m_updating = false;
};
