#include "ui/shortcuts/shortcuteditorwidget.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {
enum Column { ActionColumn = 0, ShortcutColumn, ResetColumn, ColumnCount };
}

ShortcutEditorWidget::ShortcutEditorWidget(QWidget *parent)
    : QWidget(parent)
{
    m_filterEdit = new QLineEdit(this);
    m_filterEdit->setPlaceholderText(tr("Search actions or shortcuts…"));
    m_filterEdit->setClearButtonEnabled(true);
    connect(m_filterEdit, &QLineEdit::textChanged, this, &ShortcutEditorWidget::applyFilter);

    m_table = new QTableWidget(0, ColumnCount, this);
    m_table->setHorizontalHeaderLabels({tr("Action"), tr("Shortcut"), QString()});
    m_table->horizontalHeader()->setSectionResizeMode(ActionColumn, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(ShortcutColumn, QHeaderView::Interactive);
    m_table->horizontalHeader()->resizeSection(ShortcutColumn, 170);
    m_table->horizontalHeader()->setSectionResizeMode(ResetColumn, QHeaderView::ResizeToContents);
    m_table->verticalHeader()->setVisible(false);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::NoSelection);

    // Where a refused shortcut is explained. Word-wrapped and shrinkable,
    // so a long action name can't widen the dialog.
    m_noticeLabel = new QLabel(this);
    m_noticeLabel->setWordWrap(true);
    m_noticeLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_noticeLabel->setTextFormat(Qt::PlainText);

    auto *resetAllButton = new QPushButton(tr("Reset All to Defaults"), this);
    connect(resetAllButton, &QPushButton::clicked, this, &ShortcutEditorWidget::resetAll);

    auto *bottomRow = new QHBoxLayout;
    bottomRow->addWidget(m_noticeLabel, 1);
    bottomRow->addWidget(resetAllButton);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_filterEdit);
    layout->addWidget(m_table, 1);
    layout->addLayout(bottomRow);

    populate();
}

void ShortcutEditorWidget::populate()
{
    m_entries = ShortcutManager::instance().allEntries();
    m_pending.clear();
    m_table->setRowCount(m_entries.size());

    for (int row = 0; row < m_entries.size(); ++row) {
        const ShortcutManager::Entry &entry = m_entries.at(row);
        m_pending.insert(entry.id, entry.currentSequence);

        m_table->setItem(row, ActionColumn, new QTableWidgetItem(entry.description));

        auto *editor = new QKeySequenceEdit(entry.currentSequence, m_table);
        editor->setClearButtonEnabled(true); // an action may have no shortcut at all
        connect(editor, &QKeySequenceEdit::editingFinished, this, [this, row] { handleEdited(row); });
        m_table->setCellWidget(row, ShortcutColumn, editor);

        auto *resetButton = new QPushButton(tr("Reset"), m_table);
        resetButton->setToolTip(tr("Default: %1")
                                    .arg(entry.defaultSequence.isEmpty()
                                             ? tr("none")
                                             : entry.defaultSequence.toString(QKeySequence::NativeText)));
        connect(resetButton, &QPushButton::clicked, this, [this, row] { resetRow(row); });
        m_table->setCellWidget(row, ResetColumn, resetButton);
    }
    applyFilter();
}

QString ShortcutEditorWidget::conflictFor(const QString &id, const QKeySequence &sequence) const
{
    if (sequence.isEmpty())
        return {};
    for (const ShortcutManager::Entry &entry : m_entries) {
        if (entry.id != id && m_pending.value(entry.id) == sequence)
            return entry.description;
    }
    return {};
}

void ShortcutEditorWidget::showNotice(const QString &text)
{
    m_noticeLabel->setText(text);
    m_noticeLabel->setToolTip(text);
}

void ShortcutEditorWidget::setRowSequence(int row, const QKeySequence &sequence)
{
    if (auto *editor = qobject_cast<QKeySequenceEdit *>(m_table->cellWidget(row, ShortcutColumn)))
        editor->setKeySequence(sequence);
}

void ShortcutEditorWidget::handleEdited(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    auto *editor = qobject_cast<QKeySequenceEdit *>(m_table->cellWidget(row, ShortcutColumn));
    if (!editor)
        return;

    const QString id = m_entries.at(row).id;
    const QKeySequence sequence = editor->keySequence();
    if (sequence == m_pending.value(id))
        return;

    const QString other = conflictFor(id, sequence);
    if (!other.isEmpty()) {
        showNotice(tr("%1 is already used by “%2”. Change or clear that one first.")
                       .arg(sequence.toString(QKeySequence::NativeText), other));
        setRowSequence(row, m_pending.value(id));
        return;
    }
    showNotice(QString());
    m_pending.insert(id, sequence);
}

void ShortcutEditorWidget::resetRow(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const ShortcutManager::Entry &entry = m_entries.at(row);
    const QString other = conflictFor(entry.id, entry.defaultSequence);
    if (!other.isEmpty()) {
        showNotice(tr("The default, %1, is now used by “%2”. Change or clear that one first.")
                       .arg(entry.defaultSequence.toString(QKeySequence::NativeText), other));
        return;
    }
    showNotice(QString());
    m_pending.insert(entry.id, entry.defaultSequence);
    setRowSequence(row, entry.defaultSequence);
}

void ShortcutEditorWidget::resetAll()
{
    for (int row = 0; row < m_entries.size(); ++row) {
        m_pending.insert(m_entries.at(row).id, m_entries.at(row).defaultSequence);
        setRowSequence(row, m_entries.at(row).defaultSequence);
    }
    showNotice(QString());
}

void ShortcutEditorWidget::applyFilter()
{
    const QString needle = m_filterEdit->text().trimmed();
    for (int row = 0; row < m_entries.size(); ++row) {
        const ShortcutManager::Entry &entry = m_entries.at(row);
        const QKeySequence sequence = m_pending.value(entry.id);
        const bool matches = needle.isEmpty() || entry.description.contains(needle, Qt::CaseInsensitive)
            || sequence.toString(QKeySequence::NativeText).contains(needle, Qt::CaseInsensitive)
            || sequence.toString(QKeySequence::PortableText).contains(needle, Qt::CaseInsensitive);
        m_table->setRowHidden(row, !matches);
    }
}

bool ShortcutEditorWidget::hasPendingChanges() const
{
    for (const ShortcutManager::Entry &entry : m_entries) {
        if (m_pending.value(entry.id) != entry.currentSequence)
            return true;
    }
    return false;
}

void ShortcutEditorWidget::apply()
{
    ShortcutManager &manager = ShortcutManager::instance();
    for (ShortcutManager::Entry &entry : m_entries) {
        const QKeySequence sequence = m_pending.value(entry.id);
        if (sequence == entry.currentSequence)
            continue;
        // Back to the default is stored as "no override", so a later
        // change of the built-in default reaches this user too.
        if (sequence == entry.defaultSequence)
            manager.resetToDefault(entry.id);
        else
            manager.setShortcut(entry.id, sequence);
        entry.currentSequence = sequence;
    }
}
