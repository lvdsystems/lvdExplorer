#include "ui/panels/operationspanel.h"

#include "core/ops/fileophandle.h"
#include "core/ops/opsengine.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

constexpr int kBarResolution = 1000;
const char *kFinishedProperty = "lvdFinished";

// A label that never asks for more width than it is given: long titles and
// paths are cut off (the tooltip has the whole text) instead of setting the
// dock's minimum width.
QLabel *makeShrinkableLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label->setTextFormat(Qt::PlainText);
    label->setToolTip(text);
    return label;
}

} // namespace

OperationsPanel::OperationsPanel(QWidget *parent)
    : QWidget(parent)
{
    auto *rows = new QWidget(this);
    m_rowsLayout = new QVBoxLayout(rows);
    m_rowsLayout->setContentsMargins(0, 0, 0, 0);
    m_rowsLayout->setSpacing(4);
    m_rowsLayout->addStretch(1);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(rows);

    m_emptyLabel = new QLabel(tr("No file operations."), this);
    m_emptyLabel->setEnabled(false);
    m_clearButton = new QPushButton(tr("Clear Finished"), this);
    m_clearButton->setEnabled(false);
    connect(m_clearButton, &QPushButton::clicked, this, &OperationsPanel::clearFinished);

    auto *footer = new QHBoxLayout;
    footer->addWidget(m_emptyLabel, 1);
    footer->addWidget(m_clearButton);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(scroll, 1);
    layout->addLayout(footer);

    connect(&OpsEngine::instance(), &OpsEngine::jobAdded, this, &OperationsPanel::addJob);
}

void OperationsPanel::addJob(FileOpHandle *handle, const QString &title, bool pausable)
{
    if (!handle)
        return;

    auto *row = new QFrame(this);
    row->setFrameShape(QFrame::StyledPanel);
    row->setProperty(kFinishedProperty, false);

    QLabel *titleLabel = makeShrinkableLabel(title, row);
    // An announced job is already running; a queued one may have to wait.
    QLabel *statusLabel = makeShrinkableLabel(pausable ? tr("Waiting…") : tr("Running…"), row);
    statusLabel->setEnabled(false);

    auto *bar = new QProgressBar(row);
    bar->setRange(0, kBarResolution);
    bar->setValue(0);
    bar->setTextVisible(false);
    bar->setMaximumHeight(10);
    bar->setMinimumWidth(40);

    auto *pauseButton = new QToolButton(row);
    pauseButton->setText(tr("Pause"));
    pauseButton->setVisible(pausable);
    auto *cancelButton = new QToolButton(row);
    cancelButton->setText(tr("Cancel"));

    auto *top = new QHBoxLayout;
    top->addWidget(titleLabel, 1);
    top->addWidget(pauseButton);
    top->addWidget(cancelButton);

    auto *rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(6, 4, 6, 4);
    rowLayout->setSpacing(2);
    rowLayout->addLayout(top);
    rowLayout->addWidget(bar);
    rowLayout->addWidget(statusLabel);

    // Newest at the bottom, above the stretch that keeps rows at the top.
    m_rowsLayout->insertWidget(m_rowsLayout->count() - 1, row);

    const QPointer<FileOpHandle> guard(handle);

    // `row` is the context of every connection, so removing a row drops
    // them all and nothing below can touch a deleted widget.
    connect(pauseButton, &QToolButton::clicked, row, [guard] {
        if (guard)
            guard->setPaused(!guard->isPaused());
    });
    connect(cancelButton, &QToolButton::clicked, row, [this, guard, row] {
        if (row->property(kFinishedProperty).toBool()) {
            row->deleteLater();
            QMetaObject::invokeMethod(this, &OperationsPanel::updateEmptyState, Qt::QueuedConnection);
        } else if (guard) {
            guard->cancel();
        }
    });

    connect(handle, &FileOpHandle::started, row, [statusLabel] { statusLabel->setText(tr("Running…")); });
    connect(handle, &FileOpHandle::pausedChanged, row, [pauseButton, statusLabel](bool paused) {
        pauseButton->setText(paused ? tr("Resume") : tr("Pause"));
        statusLabel->setText(paused ? tr("Paused") : tr("Running…"));
    });
    connect(handle, &FileOpHandle::progress, row,
            [guard, bar, statusLabel](int itemsDone, int itemsTotal, const QString &currentItem) {
                if (guard && guard->isPaused())
                    return;
                statusLabel->setText(tr("%1 of %2 — %3").arg(itemsDone).arg(itemsTotal).arg(currentItem));
                statusLabel->setToolTip(currentItem);
                // Bytes take over the bar as soon as there is a byte total.
                if (!bar->property("lvdBytes").toBool() && itemsTotal > 0)
                    bar->setValue(int(qint64(itemsDone) * kBarResolution / itemsTotal));
            });
    connect(handle, &FileOpHandle::byteProgress, row, [bar](qint64 bytesDone, qint64 bytesTotal) {
        if (bytesTotal <= 0)
            return;
        bar->setProperty("lvdBytes", true);
        bar->setValue(int(qBound(qint64(0), bytesDone * kBarResolution / bytesTotal, qint64(kBarResolution))));
    });
    connect(handle, &FileOpHandle::finished, row,
            [this, row, bar, statusLabel, pauseButton, cancelButton](bool wasCancelled, const QStringList &failed) {
                row->setProperty(kFinishedProperty, true);
                pauseButton->setVisible(false);
                cancelButton->setText(tr("Remove"));
                if (wasCancelled) {
                    statusLabel->setText(tr("Cancelled"));
                } else if (!failed.isEmpty()) {
                    statusLabel->setText(tr("Finished — %n item(s) failed", nullptr, failed.size()));
                    statusLabel->setToolTip(failed.join(QLatin1Char('\n')));
                    statusLabel->setEnabled(true);
                } else {
                    statusLabel->setText(tr("Finished"));
                    bar->setValue(kBarResolution);
                }
                --m_activeCount;
                emit activeCountChanged(m_activeCount);
                updateEmptyState();
            });

    ++m_activeCount;
    emit activeCountChanged(m_activeCount);
    updateEmptyState();
}

void OperationsPanel::clearFinished()
{
    const QList<QFrame *> rows = findChildren<QFrame *>();
    for (QFrame *row : rows) {
        if (row->property(kFinishedProperty).toBool()) {
            row->hide(); // so updateEmptyState() below no longer counts it
            row->setProperty(kFinishedProperty, QVariant());
            row->deleteLater();
        }
    }
    updateEmptyState();
}

void OperationsPanel::updateEmptyState()
{
    int finished = 0;
    int total = 0;
    for (int i = 0; i < m_rowsLayout->count(); ++i) {
        QWidget *row = m_rowsLayout->itemAt(i)->widget();
        if (!row || row->isHidden())
            continue;
        ++total;
        if (row->property(kFinishedProperty).toBool())
            ++finished;
    }
    m_emptyLabel->setText(total == 0 ? tr("No file operations.") : QString());
    m_clearButton->setEnabled(finished > 0);
}
