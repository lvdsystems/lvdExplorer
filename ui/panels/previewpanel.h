#pragma once

#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QSharedPointer>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QStackedWidget;
class QTimer;

// Carries a finished preview from the worker thread back to the panel. Held
// by shared pointer on both sides, so a worker that finishes after the
// panel is gone emits into an object that still exists (and whose
// connection to the panel Qt has already removed).
class PreviewRelay : public QObject
{
    Q_OBJECT

signals:
    void ready(int generation, const QImage &image, const QString &text, const QString &details);
};

// Shows what the selected file is without opening it: a picture for the
// image formats Qt can read, the beginning of the text for text files,
// and name/size/date for everything else. Files are read on a worker
// thread and only while the panel is visible.
class PreviewPanel : public QWidget
{
    Q_OBJECT

public:
    explicit PreviewPanel(QWidget *parent = nullptr);

    // The file to preview; empty for "nothing selected".
    void setPath(const QString &path);

    QSize minimumSizeHint() const override { return QSize(140, 120); }

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void load();
    void showResult(int generation, const QImage &image, const QString &text, const QString &details);
    void updateImage();

    QString m_path;
    QString m_shownPath;
    int m_generation = 0;
    QSharedPointer<PreviewRelay> m_relay;
    QTimer *m_debounce = nullptr;

    QLabel *m_nameLabel = nullptr;
    QLabel *m_detailsLabel = nullptr;
    QStackedWidget *m_stack = nullptr;
    QLabel *m_imageLabel = nullptr;
    QPlainTextEdit *m_textView = nullptr;
    QLabel *m_messageLabel = nullptr;
    QPixmap m_pixmap;
};
