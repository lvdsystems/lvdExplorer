#pragma once

#include "core/ops/batchrename.h"

#include <QDialog>
#include <QStringList>

class QComboBox;
class QLabel;
class QLineEdit;
class QCheckBox;
class QPushButton;
class QSpinBox;
class QTableWidget;

// Batch rename for a multi-selection within one pane (§2 feature list).
// Two modes: token-based Pattern ({name}, {ext}, {n}, {n:3} zero-padded
// counter) and plain/regex Find & Replace on the base name -- mirrors the
// Simple/Regex convention already used by the filter box and Finder panel.
// The naming and renaming logic itself lives in core/ops/batchrename; this
// class is only the form and the preview. Renames are applied
// synchronously: same-directory renames are fast metadata operations that
// don't need OpsEngine's async job queue.
class BatchRenameDialog : public QDialog
{
    Q_OBJECT

public:
    BatchRenameDialog(const QStringList &paths, QWidget *parent = nullptr);

signals:
    // Emitted after Apply performs at least one successful rename, so the
    // caller knows to refresh.
    void renamed();

private slots:
    void updatePreview();
    void apply();

private:
    BatchRename::Options currentOptions() const;

    QStringList m_paths;
    QVector<BatchRename::Item> m_plan;

    QComboBox *m_modeCombo = nullptr;
    QLineEdit *m_patternEdit = nullptr;
    QSpinBox *m_startNumberSpin = nullptr;

    QLineEdit *m_findEdit = nullptr;
    QLineEdit *m_replaceEdit = nullptr;
    QCheckBox *m_regexCheck = nullptr;
    QCheckBox *m_caseSensitiveCheck = nullptr;

    QTableWidget *m_previewTable = nullptr;
    QLabel *m_problemLabel = nullptr;
    QPushButton *m_applyButton = nullptr;
};
