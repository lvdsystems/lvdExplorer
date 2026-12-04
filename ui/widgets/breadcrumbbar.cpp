#include "ui/widgets/breadcrumbbar.h"

#include <QDir>
#include <QEvent>
#include <QFocusEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QStackedWidget>
#include <QToolButton>

namespace {
constexpr int kSegmentSpacing = 2;
constexpr int kSideMargin = 4;
constexpr int kMinimumWidth = 60;
} // namespace

// Splits an absolute path into (label, cumulativePath) segments, handling
// POSIX roots ("/"), Windows drive roots ("C:/") and UNC shares
// ("//server/share", which is a single root: "//server" alone is not a
// folder that can be listed).
QVector<QPair<QString, QString>> BreadcrumbBar::splitPathSegments(const QString &absolutePath)
{
    QVector<QPair<QString, QString>> segments;
    QString cleanPath = QDir::fromNativeSeparators(absolutePath);
    if (cleanPath.isEmpty())
        return segments;

    if (cleanPath.startsWith(QLatin1String("//"))) {
        const QStringList parts = cleanPath.mid(2).split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (parts.size() >= 2) {
            const QString share = QStringLiteral("//") + parts.at(0) + QLatin1Char('/') + parts.at(1);
            segments.append({QDir::toNativeSeparators(share), share});
            cleanPath = QStringList(parts.mid(2)).join(QLatin1Char('/'));
        } else {
            segments.append({QDir::toNativeSeparators(cleanPath), cleanPath});
            return segments;
        }
    } else if (cleanPath.length() >= 2 && cleanPath.at(1) == QLatin1Char(':')) {
        const QString driveLabel = cleanPath.left(2);
        segments.append({driveLabel, driveLabel + QLatin1Char('/')});
        cleanPath = cleanPath.mid(3);
    } else if (cleanPath.startsWith(QLatin1Char('/'))) {
        segments.append({QStringLiteral("/"), QStringLiteral("/")});
        cleanPath = cleanPath.mid(1);
    }

    QString accumulated = segments.isEmpty() ? QString() : segments.last().second;
    const QStringList parts = cleanPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (!accumulated.isEmpty() && !accumulated.endsWith(QLatin1Char('/')))
            accumulated += QLatin1Char('/');
        accumulated += part;
        segments.append({part, accumulated});
    }
    return segments;
}

BreadcrumbBar::BreadcrumbBar(QWidget *parent)
    : QWidget(parent)
{
    // Ignored horizontally: the parent layout must not read this widget's
    // (path-dependent) content width as a minimum. See the class comment.
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);

    m_segmentsWidget = new QWidget(this);
    m_segmentsLayout = new QHBoxLayout(m_segmentsWidget);
    m_segmentsLayout->setContentsMargins(kSideMargin, 2, kSideMargin, 2);
    m_segmentsLayout->setSpacing(kSegmentSpacing);
    // The layout would otherwise push the widget's own minimum size up to
    // the sum of its buttons.
    m_segmentsLayout->setSizeConstraint(QLayout::SetNoConstraint);
    m_segmentsWidget->installEventFilter(this);

    m_overflowButton = new QToolButton(m_segmentsWidget);
    m_overflowButton->setText(QStringLiteral("…"));
    m_overflowButton->setAutoRaise(true);
    m_overflowButton->setPopupMode(QToolButton::InstantPopup);
    m_overflowButton->setToolTip(tr("Parent folders"));
    m_overflowButton->setMenu(new QMenu(m_overflowButton));
    m_overflowButton->hide();

    m_editField = new QLineEdit(this);
    m_editField->installEventFilter(this);
    connect(m_editField, &QLineEdit::returnPressed, this, &BreadcrumbBar::commitEditing);

    m_stack = new QStackedWidget(this);
    m_stack->addWidget(m_segmentsWidget);
    m_stack->addWidget(m_editField);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    layout->addWidget(m_stack);
}

QSize BreadcrumbBar::sizeHint() const
{
    return QSize(300, m_editField->sizeHint().height() + 4);
}

QSize BreadcrumbBar::minimumSizeHint() const
{
    return QSize(kMinimumWidth, m_editField->sizeHint().height() + 4);
}

void BreadcrumbBar::setPath(const QString &path)
{
    m_path = path;
    rebuildSegments();
    m_stack->setCurrentWidget(m_segmentsWidget);
}

void BreadcrumbBar::rebuildSegments()
{
    qDeleteAll(m_segmentButtons);
    m_segmentButtons.clear();
    QLayoutItem *item = nullptr;
    while ((item = m_segmentsLayout->takeAt(0)) != nullptr)
        delete item; // widgets were deleted above; the overflow button is re-added below

    m_segments = splitPathSegments(m_path);
    m_segmentsLayout->addWidget(m_overflowButton);
    for (const auto &segment : std::as_const(m_segments)) {
        auto *button = new QToolButton(m_segmentsWidget);
        button->setText(segment.first);
        button->setAutoRaise(true);
        button->setToolTip(QDir::toNativeSeparators(segment.second));
        const QString target = segment.second;
        connect(button, &QToolButton::clicked, this, [this, target] { emit pathActivated(target); });
        m_segmentsLayout->addWidget(button);
        m_segmentButtons.append(button);
    }
    m_segmentsLayout->addStretch();
    updateOverflow();
}

// Decides which segments are shown. Works from the right: the current
// folder always shows, then as many parents as fit; the rest go into the
// "…" menu.
void BreadcrumbBar::updateOverflow()
{
    const int count = m_segmentButtons.size();
    if (count == 0) {
        m_overflowButton->hide();
        return;
    }

    for (int i = 0; i < count; ++i)
        m_segmentButtons.at(i)->setText(m_segments.at(i).first); // undo any earlier eliding

    const int available = m_segmentsWidget->width() - 2 * kSideMargin;
    const int overflowWidth = m_overflowButton->sizeHint().width() + kSegmentSpacing;

    int used = m_segmentButtons.last()->sizeHint().width();
    int firstVisible = count - 1;
    for (int i = count - 2; i >= 0; --i) {
        const int needed = m_segmentButtons.at(i)->sizeHint().width() + kSegmentSpacing;
        // Showing segment i still leaves i > 0 hidden ones behind the "…"
        // button, which then needs room too.
        const int reserve = i > 0 ? overflowWidth : 0;
        if (used + needed + reserve > available)
            break;
        used += needed;
        firstVisible = i;
    }

    for (int i = 0; i < count; ++i)
        m_segmentButtons.at(i)->setVisible(i >= firstVisible);

    const bool overflowing = firstVisible > 0;
    m_overflowButton->setVisible(overflowing);
    QMenu *menu = m_overflowButton->menu();
    menu->clear();
    for (int i = firstVisible - 1; i >= 0; --i) { // nearest parent first
        const QString target = m_segments.at(i).second;
        QAction *action = menu->addAction(m_segments.at(i).first);
        action->setToolTip(QDir::toNativeSeparators(target));
        connect(action, &QAction::triggered, this, [this, target] { emit pathActivated(target); });
    }

    // Only the current folder is showing and it still doesn't fit: elide it.
    if (firstVisible == count - 1) {
        QToolButton *last = m_segmentButtons.last();
        const int room = available - (overflowing ? overflowWidth : 0);
        if (last->sizeHint().width() > room && room > 0) {
            const int chrome = last->sizeHint().width() - last->fontMetrics().horizontalAdvance(last->text());
            last->setText(last->fontMetrics().elidedText(m_segments.last().first, Qt::ElideMiddle,
                                                           qMax(10, room - chrome)));
        }
    }
}

bool BreadcrumbBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_segmentsWidget && event->type() == QEvent::MouseButtonPress) {
        beginEditing();
        return true;
    }
    if (watched == m_segmentsWidget && event->type() == QEvent::Resize)
        updateOverflow();
    if (watched == m_editField && event->type() == QEvent::KeyPress) {
        if (static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
            cancelEditing();
            return true;
        }
    }
    // Clicking elsewhere abandons the edit -- but not the field's own
    // context menu opening, which also takes focus for a moment.
    if (watched == m_editField && event->type() == QEvent::FocusOut
        && static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason) {
        cancelEditing();
    }
    return QWidget::eventFilter(watched, event);
}

void BreadcrumbBar::beginEditing()
{
    m_editField->setText(QDir::toNativeSeparators(m_path));
    m_stack->setCurrentWidget(m_editField);
    m_editField->setFocus();
    m_editField->selectAll();
}

void BreadcrumbBar::commitEditing()
{
    const QString typed = m_editField->text().trimmed();
    m_stack->setCurrentWidget(m_segmentsWidget);
    if (!typed.isEmpty())
        emit pathActivated(QDir::fromNativeSeparators(typed));
}

void BreadcrumbBar::cancelEditing()
{
    m_stack->setCurrentWidget(m_segmentsWidget);
}
