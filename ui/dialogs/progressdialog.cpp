#include "ui/dialogs/progressdialog.h"

#include "core/ops/fileophandle.h"

#include <QCloseEvent>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace {

// The bar works in 0..1000 rather than in bytes: QProgressBar takes ints,
// and a byte total overflows one past 2 GB.
constexpr int kBarResolution = 1000;

QString formatDuration(qint64 seconds)
{
    if (seconds < 60)
        return ProgressDialog::tr("%1 s").arg(seconds);
    if (seconds < 3600)
        return ProgressDialog::tr("%1 min %2 s").arg(seconds / 60).arg(seconds % 60);
    return ProgressDialog::tr("%1 h %2 min").arg(seconds / 3600).arg((seconds % 3600) / 60);
}

} // namespace

ProgressDialog::ProgressDialog(const QString &title, FileOpHandle *handle, QWidget *parent)
    : QDialog(parent)
    , m_handle(handle)
{
    setWindowTitle(title);
    setAttribute(Qt::WA_DeleteOnClose);
    resize(420, 140);

    m_itemLabel = new QLabel(tr("Starting…"), this);
    m_itemLabel->setTextFormat(Qt::PlainText);
    // A long file name must not widen the dialog: it is elided by the
    // label's own size policy instead.
    m_itemLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    m_progressBar = new QProgressBar(this);
    m_progressBar->setRange(0, 0); // indeterminate until the first progress signal arrives

    m_detailLabel = new QLabel(this);
    m_detailLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    m_cancelButton = new QPushButton(tr("Cancel"), this);
    connect(m_cancelButton, &QPushButton::clicked, this, [this] {
        if (m_handle)
            m_handle->cancel();
        m_cancelButton->setEnabled(false);
        m_itemLabel->setText(tr("Cancelling…"));
    });

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_itemLabel);
    layout->addWidget(m_progressBar);
    layout->addWidget(m_detailLabel);
    layout->addWidget(m_cancelButton, 0, Qt::AlignRight);

    connect(handle, &FileOpHandle::progress, this, &ProgressDialog::handleProgress);
    connect(handle, &FileOpHandle::byteProgress, this, &ProgressDialog::handleByteProgress);
    connect(handle, &FileOpHandle::finished, this, &ProgressDialog::handleFinished);

    m_elapsed.start();
    show();
}

void ProgressDialog::closeEvent(QCloseEvent *event)
{
    // Closing the window while the job runs means "stop it", not "let it
    // carry on where I can't see or cancel it".
    if (!m_finished && m_handle) {
        m_handle->cancel();
        m_cancelButton->setEnabled(false);
        m_itemLabel->setText(tr("Cancelling…"));
        event->ignore();
        return;
    }
    QDialog::closeEvent(event);
}

void ProgressDialog::handleProgress(int itemsDone, int itemsTotal, const QString &currentItem)
{
    if (!m_usingBytes && itemsTotal > 0) {
        m_progressBar->setRange(0, itemsTotal);
        m_progressBar->setValue(itemsDone);
        m_detailLabel->setText(tr("%1 of %2 items").arg(itemsDone).arg(itemsTotal));
    }
    if (m_cancelButton->isEnabled())
        m_itemLabel->setText(m_itemLabel->fontMetrics().elidedText(currentItem, Qt::ElideMiddle, m_itemLabel->width()));
}

void ProgressDialog::handleByteProgress(qint64 bytesDone, qint64 bytesTotal)
{
    if (bytesTotal <= 0)
        return;
    m_usingBytes = true;

    m_progressBar->setRange(0, kBarResolution);
    m_progressBar->setValue(static_cast<int>(qBound(qint64(0), bytesDone * kBarResolution / bytesTotal, qint64(kBarResolution))));

    const QLocale locale = QLocale::system();
    QString detail = tr("%1 of %2").arg(locale.formattedDataSize(bytesDone), locale.formattedDataSize(bytesTotal));

    // Speed and time left only once there is something to average over.
    const qint64 elapsedMs = m_elapsed.elapsed();
    if (elapsedMs > 1500 && bytesDone > 0) {
        const double bytesPerSecond = bytesDone * 1000.0 / elapsedMs;
        detail += tr(" — %1/s").arg(locale.formattedDataSize(static_cast<qint64>(bytesPerSecond)));
        if (bytesDone < bytesTotal && bytesPerSecond > 0)
            detail += tr(" — %1 left").arg(formatDuration(static_cast<qint64>((bytesTotal - bytesDone) / bytesPerSecond)));
    }
    m_detailLabel->setText(detail);
}

void ProgressDialog::handleFinished(bool wasCancelled, const QStringList &failedItems)
{
    m_finished = true;
    m_cancelButton->setEnabled(false);

    if (!failedItems.isEmpty() && m_reportFailures) {
        QMessageBox::warning(this, windowTitle(),
            tr("Some items could not be processed:\n%1").arg(failedItems.join(QLatin1Char('\n'))));
    } else if (wasCancelled) {
        // Brief visible confirmation before closing rather than vanishing.
        m_itemLabel->setText(tr("Cancelled."));
        QTimer::singleShot(800, this, &QDialog::close);
        return;
    }

    close();
}
