#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QPointer>

class QLabel;
class QProgressBar;
class QPushButton;
class FileOpHandle;

// Non-modal progress UI for one background job (an OpsEngine submission, an
// archive extraction, a zip creation). Non-modal deliberately: a job
// running in the background must not block browsing in other panes,
// consistent with every other async operation in this app.
class ProgressDialog : public QDialog
{
    Q_OBJECT

public:
    // title is shown as the window title (e.g. "Copying", "Moving",
    // "Deleting"); the dialog wires itself to handle's signals, cancels
    // through that same handle, and deletes itself once the job finishes.
    ProgressDialog(const QString &title, FileOpHandle *handle, QWidget *parent = nullptr);

    // Off for callers that handle the failed items themselves (a Trash
    // delete that goes on to offer a permanent delete instead).
    void setReportFailures(bool report) { m_reportFailures = report; }

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void handleProgress(int itemsDone, int itemsTotal, const QString &currentItem);
    void handleByteProgress(qint64 bytesDone, qint64 bytesTotal);
    void handleFinished(bool wasCancelled, const QStringList &failedItems);

private:
    QPointer<FileOpHandle> m_handle;
    QLabel *m_itemLabel = nullptr;
    QLabel *m_detailLabel = nullptr;
    QProgressBar *m_progressBar = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QElapsedTimer m_elapsed;
    bool m_finished = false;
    bool m_usingBytes = false;
    bool m_reportFailures = true;
};
