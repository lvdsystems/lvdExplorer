#include "ui/panels/previewpanel.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QImageReader>
#include <QLabel>
#include <QLocale>
#include <QPlainTextEdit>
#include <QStackedWidget>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>

namespace {

constexpr qint64 kTextHeadBytes = 64 * 1024;
constexpr qint64 kMaxImageFileBytes = 256LL * 1024 * 1024;
constexpr int kMaxImageSide = 1600;

struct PreviewData
{
    QImage image;
    QString text;
    QString details;
};

// Runs on a worker thread.
PreviewData buildPreview(const QString &path)
{
    PreviewData data;
    const QFileInfo info(path);
    const QLocale locale = QLocale::system();
    if (!info.exists()) {
        data.details = PreviewPanel::tr("No preview available.");
        return data;
    }

    const QString modified = locale.toString(info.lastModified(), QLocale::ShortFormat);
    if (info.isDir()) {
        data.details = PreviewPanel::tr("Folder — %1").arg(modified);
        return data;
    }
    data.details = QStringLiteral("%1 — %2").arg(locale.formattedDataSize(info.size()), modified);

    if (info.size() <= kMaxImageFileBytes && !QImageReader::imageFormat(path).isEmpty()) {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const QSize size = reader.size();
        if (size.isValid()) {
            data.details += QStringLiteral(" — %1 × %2").arg(size.width()).arg(size.height());
            // Decode straight to preview size: a 50-megapixel photo never
            // exists in memory at full resolution.
            if (size.width() > kMaxImageSide || size.height() > kMaxImageSide)
                reader.setScaledSize(size.scaled(kMaxImageSide, kMaxImageSide, Qt::KeepAspectRatio));
        }
        data.image = reader.read();
        if (!data.image.isNull())
            return data;
    }

    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        const QByteArray head = file.read(kTextHeadBytes);
        // A NUL byte is the same "this is binary" test the content search uses.
        if (!head.isEmpty() && !head.contains('\0')) {
            data.text = QString::fromUtf8(head);
            if (info.size() > head.size())
                data.text += QStringLiteral("\n…");
        }
    }
    return data;
}

} // namespace

PreviewPanel::PreviewPanel(QWidget *parent)
    : QWidget(parent)
    , m_relay(QSharedPointer<PreviewRelay>::create())
{
    m_nameLabel = new QLabel(this);
    m_nameLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_nameLabel->setTextFormat(Qt::PlainText);
    QFont bold = m_nameLabel->font();
    bold.setBold(true);
    m_nameLabel->setFont(bold);

    m_detailsLabel = new QLabel(this);
    m_detailsLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_detailsLabel->setTextFormat(Qt::PlainText);
    m_detailsLabel->setEnabled(false);

    m_imageLabel = new QLabel(this);
    m_imageLabel->setAlignment(Qt::AlignCenter);
    // Ignored both ways: the picture is scaled to the room there is, and
    // must never be what decides how small the dock can get.
    m_imageLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

    m_textView = new QPlainTextEdit(this);
    m_textView->setReadOnly(true);
    m_textView->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_textView->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

    m_messageLabel = new QLabel(tr("Select a file to preview it."), this);
    m_messageLabel->setAlignment(Qt::AlignCenter);
    m_messageLabel->setWordWrap(true);
    m_messageLabel->setEnabled(false);

    m_stack = new QStackedWidget(this);
    m_stack->addWidget(m_messageLabel);
    m_stack->addWidget(m_imageLabel);
    m_stack->addWidget(m_textView);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_nameLabel);
    layout->addWidget(m_detailsLabel);
    layout->addWidget(m_stack, 1);

    // Arrowing down a folder changes the selection many times a second;
    // only the file the selection comes to rest on is read.
    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(150);
    connect(m_debounce, &QTimer::timeout, this, &PreviewPanel::load);
    connect(m_relay.data(), &PreviewRelay::ready, this, &PreviewPanel::showResult);
}

void PreviewPanel::setPath(const QString &path)
{
    m_path = path;
    if (isVisible())
        m_debounce->start();
}

void PreviewPanel::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_shownPath != m_path)
        m_debounce->start();
}

void PreviewPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateImage();
}

void PreviewPanel::load()
{
    ++m_generation;
    m_shownPath = m_path;
    m_nameLabel->setText(QFileInfo(m_path).fileName());
    m_nameLabel->setToolTip(QDir::toNativeSeparators(m_path));

    if (m_path.isEmpty()) {
        m_pixmap = QPixmap();
        m_detailsLabel->clear();
        m_messageLabel->setText(tr("Select a file to preview it."));
        m_stack->setCurrentWidget(m_messageLabel);
        return;
    }

    const int generation = m_generation;
    const QString path = m_path;
    const QSharedPointer<PreviewRelay> relay = m_relay;
    QThreadPool::globalInstance()->start([generation, path, relay] {
        const PreviewData data = buildPreview(path);
        emit relay->ready(generation, data.image, data.text, data.details);
    });
}

void PreviewPanel::showResult(int generation, const QImage &image, const QString &text, const QString &details)
{
    if (generation != m_generation)
        return; // the selection has moved on since this was started

    m_detailsLabel->setText(details);
    m_detailsLabel->setToolTip(details);
    if (!image.isNull()) {
        m_pixmap = QPixmap::fromImage(image);
        m_stack->setCurrentWidget(m_imageLabel);
        updateImage();
    } else if (!text.isEmpty()) {
        m_pixmap = QPixmap();
        m_textView->setPlainText(text);
        m_stack->setCurrentWidget(m_textView);
    } else {
        m_pixmap = QPixmap();
        m_messageLabel->setText(tr("No preview available."));
        m_stack->setCurrentWidget(m_messageLabel);
    }
}

void PreviewPanel::updateImage()
{
    if (m_pixmap.isNull() || m_stack->currentWidget() != m_imageLabel)
        return;
    const QSize room = m_imageLabel->size();
    if (room.isEmpty())
        return;
    // Shrunk to fit, never blown up beyond its own pixels.
    if (m_pixmap.width() <= room.width() && m_pixmap.height() <= room.height())
        m_imageLabel->setPixmap(m_pixmap);
    else
        m_imageLabel->setPixmap(m_pixmap.scaled(room, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}
