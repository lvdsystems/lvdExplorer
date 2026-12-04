#pragma once

#include "core/ops/foldercompare.h"

#include <QAtomicInt>
#include <QDialog>
#include <QSharedPointer>
#include <QVector>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

// Folder diff by name/size/date, optionally recursive and by content, with
// one-way synchronisation: the selected rows can be copied from A to B or
// from B to A. Prefilled with two paths when available (e.g. the two most
// recently focused distinct panes) but always editable/browsable, so it
// works from any pane layout, not just a 2-pane one.
//
// The comparison runs off the UI thread. Copies go through OpsEngine like
// any other copy -- same conflict prompt, same progress, same safety rules
// -- and nothing is ever deleted from either side.
class FolderCompareDialog : public QDialog
{
    Q_OBJECT

public:
    FolderCompareDialog(const QString &folderA, const QString &folderB, QWidget *parent = nullptr);
    ~FolderCompareDialog() override;

    // The folders came from panes locked read-only: copying into such a
    // side is refused for as long as its path is the one given here.
    void setReadOnlySides(bool readOnlyA, bool readOnlyB);

private slots:
    void browseA();
    void browseB();
    void compare();

private:
    void handleFinished(int generation, const QVector<FolderCompareEntry> &entries, bool wasCancelled);
    void populate();
    void applyRowFilter();
    void updateButtons();
    void copySelection(bool toB);
    void setRunning(bool running);
    QString folderA() const;
    QString folderB() const;

    QLineEdit *m_folderAEdit = nullptr;
    QLineEdit *m_folderBEdit = nullptr;
    QCheckBox *m_recursiveCheck = nullptr;
    QCheckBox *m_contentCheck = nullptr;
    QCheckBox *m_hideIdenticalCheck = nullptr;
    QPushButton *m_compareButton = nullptr;
    QLabel *m_summaryLabel = nullptr;
    QTableWidget *m_resultsTable = nullptr;
    QPushButton *m_copyToBButton = nullptr;
    QPushButton *m_copyToAButton = nullptr;

    QVector<FolderCompareEntry> m_entries;
    // The folders m_entries was computed for (the edits may have changed).
    QString m_comparedA;
    QString m_comparedB;
    QString m_readOnlyPathA;
    QString m_readOnlyPathB;
    QSharedPointer<QAtomicInt> m_cancelled;
    int m_generation = 0;
    int m_pendingCopies = 0;
    bool m_running = false;
};
