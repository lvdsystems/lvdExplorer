#include "ui/dialogs/duplicatesdialog.h"

#include "core/ops/fileophandle.h"
#include "core/ops/fileoprequest.h"
#include "core/ops/opsengine.h"
#include "ui/dialogs/progressdialog.h"

#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QThreadPool>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
constexpr int kPathRole = Qt::UserRole;
}

DuplicatesDialog::DuplicatesDialog(const QString &folder, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Find Duplicate Files"));
    resize(760, 520);

    m_folderEdit = new QLineEdit(QDir::toNativeSeparators(folder), this);
    auto *browseButton = new QPushButton(tr("Browse…"), this);
    m_recursiveCheck = new QCheckBox(tr("Include subfolders"), this);
    m_recursiveCheck->setChecked(true);
    m_findButton = new QPushButton(tr("Find"), this);
    m_findButton->setDefault(true);

    auto *folderRow = new QHBoxLayout;
    folderRow->addWidget(new QLabel(tr("In:"), this));
    folderRow->addWidget(m_folderEdit, 1);
    folderRow->addWidget(browseButton);

    auto *optionsRow = new QHBoxLayout;
    optionsRow->addWidget(m_recursiveCheck);
    optionsRow->addStretch(1);
    optionsRow->addWidget(m_findButton);

    m_progressBar = new QProgressBar(this);
    m_progressBar->setVisible(false);
    m_statusLabel = new QLabel(tr("Files are compared by content, not by name."), this);
    m_statusLabel->setWordWrap(true);

    m_tree = new QTreeWidget(this);
    m_tree->setHeaderLabels({tr("File"), tr("Folder"), tr("Modified")});
    m_tree->setUniformRowHeights(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_tree->header()->resizeSection(0, 280);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);

    m_tickButton = new QPushButton(tr("Tick All but One per Group"), this);
    m_untickButton = new QPushButton(tr("Untick All"), this);
    m_deleteButton = new QPushButton(tr("Move Ticked to Trash"), this);
    auto *closeButton = new QPushButton(tr("Close"), this);

    auto *actionsRow = new QHBoxLayout;
    actionsRow->addWidget(m_tickButton);
    actionsRow->addWidget(m_untickButton);
    actionsRow->addStretch(1);
    actionsRow->addWidget(m_deleteButton);
    actionsRow->addWidget(closeButton);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(folderRow);
    layout->addLayout(optionsRow);
    layout->addWidget(m_progressBar);
    layout->addWidget(m_statusLabel);
    layout->addWidget(m_tree, 1);
    layout->addLayout(actionsRow);

    connect(browseButton, &QPushButton::clicked, this, &DuplicatesDialog::browse);
    connect(m_findButton, &QPushButton::clicked, this, &DuplicatesDialog::startOrStop);
    connect(m_tickButton, &QPushButton::clicked, this, &DuplicatesDialog::tickAllButOne);
    connect(m_untickButton, &QPushButton::clicked, this, &DuplicatesDialog::untickAll);
    connect(m_deleteButton, &QPushButton::clicked, this, &DuplicatesDialog::deleteTicked);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::close);
    connect(m_tree, &QTreeWidget::itemChanged, this, [this] {
        if (!m_updating)
            updateSummary();
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        const QString path = item->data(0, kPathRole).toString();
        if (!path.isEmpty())
            emit showInPaneRequested(QFileInfo(path).absolutePath(), path);
    });

    updateSummary();
}

DuplicatesDialog::~DuplicatesDialog()
{
    if (m_cancelled)
        m_cancelled->storeRelaxed(1);
}

void DuplicatesDialog::browse()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Find Duplicates In"), m_folderEdit->text());
    if (!dir.isEmpty())
        m_folderEdit->setText(QDir::toNativeSeparators(dir));
}

void DuplicatesDialog::setRunning(bool running)
{
    m_running = running;
    m_findButton->setText(running ? tr("Stop") : tr("Find"));
    m_progressBar->setVisible(running);
    m_folderEdit->setEnabled(!running);
    m_recursiveCheck->setEnabled(!running);
    updateSummary();
}

void DuplicatesDialog::startOrStop()
{
    if (m_running) {
        m_cancelled->storeRelaxed(1);
        return;
    }

    const QString folder = QDir::fromNativeSeparators(m_folderEdit->text().trimmed());
    if (!QFileInfo(folder).isDir()) {
        m_statusLabel->setText(tr("Enter a valid folder to search in."));
        return;
    }

    m_tree->clear();
    m_cancelled = QSharedPointer<QAtomicInt>::create(0);
    const int generation = ++m_generation;
    m_progressBar->setRange(0, 0); // busy until the first count comes in
    m_statusLabel->setText(tr("Looking for files of the same size…"));
    setRunning(true);

    auto *task = new DuplicateFinderTask(folder, m_recursiveCheck->isChecked(), m_cancelled);
    connect(task, &DuplicateFinderTask::progress, this, [this, generation](int done, int total) {
        if (generation != m_generation)
            return;
        m_progressBar->setRange(0, qMax(total, 1));
        m_progressBar->setValue(done);
        m_statusLabel->setText(tr("Comparing %1 of %2 candidate files…").arg(done).arg(total));
    });
    connect(task, &DuplicateFinderTask::finished, this,
            [this, generation](const QVector<DuplicateGroup> &groups, bool wasCancelled) {
                handleFinished(generation, groups, wasCancelled);
            });
    QThreadPool::globalInstance()->start(task);
}

void DuplicatesDialog::handleFinished(int generation, const QVector<DuplicateGroup> &groups, bool wasCancelled)
{
    if (generation != m_generation)
        return;

    const QLocale locale = QLocale::system();
    m_updating = true;
    for (const DuplicateGroup &group : groups) {
        auto *groupItem = new QTreeWidgetItem(m_tree);
        groupItem->setText(0, tr("%1 copies — %2 each").arg(group.paths.size()).arg(locale.formattedDataSize(group.size)));
        groupItem->setData(0, Qt::UserRole + 1, group.size);
        groupItem->setFirstColumnSpanned(true);
        groupItem->setFlags(Qt::ItemIsEnabled);
        for (const QString &path : group.paths) {
            const QFileInfo info(path);
            auto *fileItem = new QTreeWidgetItem(groupItem);
            fileItem->setText(0, info.fileName());
            fileItem->setText(1, QDir::toNativeSeparators(info.absolutePath()));
            fileItem->setText(2, locale.toString(info.lastModified(), QLocale::ShortFormat));
            fileItem->setToolTip(0, QDir::toNativeSeparators(path));
            fileItem->setData(0, kPathRole, path);
            fileItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            fileItem->setCheckState(0, Qt::Unchecked);
        }
    }
    m_tree->expandAll();
    m_updating = false;

    setRunning(false);
    if (wasCancelled)
        m_statusLabel->setText(tr("Stopped."));
}

void DuplicatesDialog::tickAllButOne()
{
    m_updating = true;
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int i = 0; i < group->childCount(); ++i)
            group->child(i)->setCheckState(0, i == 0 ? Qt::Unchecked : Qt::Checked);
    }
    m_updating = false;
    updateSummary();
}

void DuplicatesDialog::untickAll()
{
    m_updating = true;
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int i = 0; i < group->childCount(); ++i)
            group->child(i)->setCheckState(0, Qt::Unchecked);
    }
    m_updating = false;
    updateSummary();
}

void DuplicatesDialog::updateSummary()
{
    int groups = 0;
    int ticked = 0;
    qint64 wasted = 0;
    qint64 tickedBytes = 0;
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        const QTreeWidgetItem *group = m_tree->topLevelItem(g);
        const qint64 size = group->data(0, Qt::UserRole + 1).toLongLong();
        ++groups;
        wasted += size * (group->childCount() - 1);
        for (int i = 0; i < group->childCount(); ++i) {
            if (group->child(i)->checkState(0) == Qt::Checked) {
                ++ticked;
                tickedBytes += size;
            }
        }
    }

    const bool hasResults = groups > 0;
    m_tickButton->setEnabled(hasResults && !m_running);
    m_untickButton->setEnabled(ticked > 0 && !m_running);
    m_deleteButton->setEnabled(ticked > 0 && !m_running);
    if (m_running)
        return;

    const QLocale locale = QLocale::system();
    if (!hasResults) {
        if (m_generation > 0)
            m_statusLabel->setText(tr("No duplicate files found."));
        return;
    }
    QString text = tr("%1 group(s) of identical files; removing the extra copies would free %2.")
                       .arg(groups)
                       .arg(locale.formattedDataSize(wasted));
    if (ticked > 0)
        text += QLatin1Char(' ') + tr("Ticked: %1 file(s), %2.").arg(ticked).arg(locale.formattedDataSize(tickedBytes));
    m_statusLabel->setText(text);
}

void DuplicatesDialog::deleteTicked()
{
    QStringList paths;
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        const QTreeWidgetItem *group = m_tree->topLevelItem(g);
        int tickedInGroup = 0;
        for (int i = 0; i < group->childCount(); ++i) {
            if (group->child(i)->checkState(0) == Qt::Checked) {
                ++tickedInGroup;
                paths.append(group->child(i)->data(0, kPathRole).toString());
            }
        }
        // The whole point is to keep one. Refused outright rather than
        // asked about: there is no version of this the user wants by
        // accident, and deleting single files is what the panes are for.
        if (tickedInGroup == group->childCount()) {
            QMessageBox::warning(this, windowTitle(),
                                 tr("Every copy of “%1” is ticked. Untick at least one copy in each group: this "
                                    "tool never deletes the last copy of a file.")
                                     .arg(group->child(0)->text(0)));
            return;
        }
    }
    if (paths.isEmpty())
        return;

    if (QMessageBox::question(this, windowTitle(), tr("Move %n ticked file(s) to the Trash?", nullptr, paths.size()))
        != QMessageBox::Yes) {
        return;
    }

    FileOpRequest request;
    request.kind = FileOpKind::Delete;
    request.sourcePaths = paths;
    FileOpHandle *handle = OpsEngine::instance().submit(request);
    if (!handle)
        return;
    new ProgressDialog(tr("Deleting"), handle, this);
    connect(handle, &FileOpHandle::finished, this, [this](bool, const QStringList &) { pruneMissing(); });
}

// After a delete: drop the files that are gone, and the groups that are no
// longer groups.
void DuplicatesDialog::pruneMissing()
{
    m_updating = true;
    for (int g = m_tree->topLevelItemCount() - 1; g >= 0; --g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int i = group->childCount() - 1; i >= 0; --i) {
            if (!QFileInfo::exists(group->child(i)->data(0, kPathRole).toString()))
                delete group->takeChild(i);
        }
        if (group->childCount() < 2) {
            delete m_tree->takeTopLevelItem(g);
        } else {
            const qint64 size = group->data(0, Qt::UserRole + 1).toLongLong();
            group->setText(0, tr("%1 copies — %2 each")
                                  .arg(group->childCount())
                                  .arg(QLocale::system().formattedDataSize(size)));
        }
    }
    m_updating = false;
    updateSummary();
}
