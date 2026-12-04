#pragma once

#include <QPair>
#include <QVector>
#include <QWidget>

class QHBoxLayout;
class QLineEdit;
class QStackedWidget;
class QToolButton;

// Clickable path segments that switch to a plain editable text field on a
// click in the empty area (or via beginEditing(), bound to Ctrl+L).
//
// The bar never asks for more width than it is given: when the path
// doesn't fit, leading segments are folded into a "…" button whose menu
// lists them, and the last segment is elided if even that alone is too
// wide. Without this the bar's minimum width was the full path, which made
// the pane -- and through the splitters the whole window -- impossible to
// shrink below the deepest open folder.
class BreadcrumbBar : public QWidget
{
    Q_OBJECT

public:
    explicit BreadcrumbBar(QWidget *parent = nullptr);

    void setPath(const QString &path);
    QString path() const { return m_path; }

    void beginEditing();

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    // (label, path) per segment, root first. Public for the tests.
    static QVector<QPair<QString, QString>> splitPathSegments(const QString &absolutePath);

signals:
    void pathActivated(const QString &path);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void rebuildSegments();
    void updateOverflow();
    void commitEditing();
    void cancelEditing();

    QString m_path;
    QWidget *m_segmentsWidget = nullptr;
    QHBoxLayout *m_segmentsLayout = nullptr;
    QLineEdit *m_editField = nullptr;
    QStackedWidget *m_stack = nullptr;
    QToolButton *m_overflowButton = nullptr;
    QVector<QToolButton *> m_segmentButtons;
    QVector<QPair<QString, QString>> m_segments;
};
