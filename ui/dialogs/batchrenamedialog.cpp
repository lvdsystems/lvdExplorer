#include "ui/dialogs/batchrenamedialog.h"

#include "ui/undo/undomanager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

BatchRenameDialog::BatchRenameDialog(const QStringList &paths, QWidget *parent)
    : QDialog(parent)
    , m_paths(paths)
{
    setWindowTitle(tr("Batch Rename — %1 items").arg(paths.size()));
    resize(560, 420);

    m_modeCombo = new QComboBox(this);
    m_modeCombo->addItem(tr("Pattern"));
    m_modeCombo->addItem(tr("Find && Replace"));

    // Pattern mode page
    auto *patternPage = new QWidget(this);
    m_patternEdit = new QLineEdit(patternPage);
    m_patternEdit->setText(QStringLiteral("{name}.{ext}"));
    m_startNumberSpin = new QSpinBox(patternPage);
    m_startNumberSpin->setRange(0, 999999);
    m_startNumberSpin->setValue(1);
    auto *patternForm = new QFormLayout(patternPage);
    patternForm->addRow(tr("Pattern:"), m_patternEdit);
    patternForm->addRow(tr("Start number:"), m_startNumberSpin);
    patternForm->addRow(QString(), new QLabel(tr("Tokens: {name} {ext} {n} {n:3}"), patternPage));

    // Find & Replace mode page
    auto *findPage = new QWidget(this);
    m_findEdit = new QLineEdit(findPage);
    m_replaceEdit = new QLineEdit(findPage);
    m_regexCheck = new QCheckBox(tr("Regex"), findPage);
    m_caseSensitiveCheck = new QCheckBox(tr("Case sensitive"), findPage);
    auto *findForm = new QFormLayout(findPage);
    findForm->addRow(tr("Find:"), m_findEdit);
    findForm->addRow(tr("Replace with:"), m_replaceEdit);
    auto *findOptionsRow = new QWidget(findPage);
    auto *findOptionsLayout = new QHBoxLayout(findOptionsRow);
    findOptionsLayout->setContentsMargins(0, 0, 0, 0);
    findOptionsLayout->addWidget(m_regexCheck);
    findOptionsLayout->addWidget(m_caseSensitiveCheck);
    findOptionsLayout->addStretch();
    findForm->addRow(QString(), findOptionsRow);

    auto *stack = new QStackedWidget(this);
    stack->addWidget(patternPage);
    stack->addWidget(findPage);
    connect(m_modeCombo, &QComboBox::currentIndexChanged, stack, &QStackedWidget::setCurrentIndex);

    m_previewTable = new QTableWidget(0, 2, this);
    m_previewTable->setHorizontalHeaderLabels({tr("Original"), tr("New Name")});
    m_previewTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_previewTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_previewTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_previewTable->setSelectionMode(QAbstractItemView::NoSelection);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_applyButton = buttons->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_applyButton, &QPushButton::clicked, this, &BatchRenameDialog::apply);

    m_problemLabel = new QLabel(this);
    m_problemLabel->setWordWrap(true);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_modeCombo);
    layout->addWidget(stack);
    layout->addWidget(new QLabel(tr("Preview:"), this));
    layout->addWidget(m_previewTable, 1);
    layout->addWidget(m_problemLabel);
    layout->addWidget(buttons);

    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, &BatchRenameDialog::updatePreview);
    connect(m_patternEdit, &QLineEdit::textChanged, this, &BatchRenameDialog::updatePreview);
    connect(m_startNumberSpin, &QSpinBox::valueChanged, this, &BatchRenameDialog::updatePreview);
    connect(m_findEdit, &QLineEdit::textChanged, this, &BatchRenameDialog::updatePreview);
    connect(m_replaceEdit, &QLineEdit::textChanged, this, &BatchRenameDialog::updatePreview);
    connect(m_regexCheck, &QCheckBox::toggled, this, &BatchRenameDialog::updatePreview);
    connect(m_caseSensitiveCheck, &QCheckBox::toggled, this, &BatchRenameDialog::updatePreview);

    updatePreview();
}

BatchRename::Options BatchRenameDialog::currentOptions() const
{
    BatchRename::Options options;
    options.mode = m_modeCombo->currentIndex() == 0 ? BatchRename::Options::Mode::Pattern
                                                    : BatchRename::Options::Mode::FindReplace;
    options.pattern = m_patternEdit->text();
    options.startNumber = m_startNumberSpin->value();
    options.find = m_findEdit->text();
    options.replace = m_replaceEdit->text();
    options.regex = m_regexCheck->isChecked();
    options.caseSensitive = m_caseSensitiveCheck->isChecked();
    return options;
}

void BatchRenameDialog::updatePreview()
{
    m_plan = BatchRename::plan(m_paths, currentOptions());

    int invalid = 0;
    int duplicates = 0;
    int existing = 0;
    m_previewTable->setRowCount(m_plan.size());
    for (int i = 0; i < m_plan.size(); ++i) {
        const BatchRename::Item &item = m_plan.at(i);
        auto *originalItem = new QTableWidgetItem(QFileInfo(item.sourcePath).fileName());
        auto *newItem = new QTableWidgetItem(item.newName);

        switch (item.status) {
        case BatchRename::Status::InvalidName:
            ++invalid;
            newItem->setToolTip(tr("Not a valid file name."));
            break;
        case BatchRename::Status::Duplicate:
            ++duplicates;
            newItem->setToolTip(tr("Another item in this batch would get the same name."));
            break;
        case BatchRename::Status::TargetExists:
            ++existing;
            newItem->setToolTip(tr("An item with this name already exists in the folder."));
            break;
        case BatchRename::Status::Unchanged:
            newItem->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
            break;
        case BatchRename::Status::Ok:
            break;
        }
        if (!newItem->toolTip().isEmpty())
            newItem->setForeground(Qt::red);

        m_previewTable->setItem(i, 0, originalItem);
        m_previewTable->setItem(i, 1, newItem);
    }

    QStringList problems;
    if (invalid > 0)
        problems.append(tr("%n invalid name(s)", nullptr, invalid));
    if (duplicates > 0)
        problems.append(tr("%n duplicate name(s)", nullptr, duplicates));
    if (existing > 0)
        problems.append(tr("%n name(s) already taken", nullptr, existing));
    m_problemLabel->setText(problems.isEmpty() ? QString() : tr("Cannot apply: %1.").arg(problems.join(QStringLiteral(", "))));
    m_problemLabel->setVisible(!problems.isEmpty());
    m_applyButton->setEnabled(BatchRename::canApply(m_plan));
}

void BatchRenameDialog::apply()
{
    // Planned again right before applying: the folder may have changed
    // since the preview was last drawn.
    m_plan = BatchRename::plan(m_paths, currentOptions());
    if (!BatchRename::canApply(m_plan)) {
        updatePreview();
        return;
    }

    QStringList failed;
    QStringList renamedFrom;
    QStringList renamedTo;
    const int renamedCount = BatchRename::apply(m_plan, &failed, &renamedFrom, &renamedTo);
    UndoManager::instance().record(UndoManager::Kind::Rename, renamedFrom, renamedTo);

    if (!failed.isEmpty()) {
        QMessageBox::warning(this, tr("Batch Rename"),
            tr("Could not rename the following items:\n%1").arg(failed.join(QLatin1Char('\n'))));
    }

    if (renamedCount > 0)
        emit renamed();

    accept();
}
