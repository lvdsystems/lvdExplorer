#include "ui/dialogs/foldercomparedialog.h"

#include "core/ops/fileophandle.h"
#include "core/ops/fileoprequest.h"
#include "core/ops/fsutil.h"
#include "core/ops/opsengine.h"
#include "ui/dialogs/progressdialog.h"
#include "ui/settings/viewsettings.h"

#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMap>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QTableWidget>
#include <QThreadPool>
#include <QVBoxLayout>

namespace {

constexpr int kEntryRole = Qt::UserRole;

QString formatSize(qint64 bytes)
{
    if (bytes < 0)
        return {};
    return QLocale::system().formattedDataSize(bytes);
}

QString statusText(const FolderCompareEntry &entry)
{
    if (entry.onlyInA())
        return FolderCompareDialog::tr("Only in A");
    if (entry.onlyInB())
        return FolderCompareDialog::tr("Only in B");
    if (entry.typeMismatch)
        return FolderCompareDialog::tr("File on one side, folder on the other");
    if (entry.differs()) {
        if (entry.newerInA())
            return FolderCompareDialog::tr("Different (A is newer)");
        if (entry.newerInB())
            return FolderCompareDialog::tr("Different (B is newer)");
        return FolderCompareDialog::tr("Different");
    }
    return entry.isDir ? FolderCompareDialog::tr("In both") : FolderCompareDialog::tr("Identical");
}

} // namespace

FolderCompareDialog::FolderCompareDialog(const QString &folderA, const QString &folderB, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Compare Folders"));
    resize(860, 520);

    m_folderAEdit = new QLineEdit(QDir::toNativeSeparators(folderA), this);
    m_folderBEdit = new QLineEdit(QDir::toNativeSeparators(folderB), this);
    auto *browseAButton = new QPushButton(tr("Browse…"), this);
    auto *browseBButton = new QPushButton(tr("Browse…"), this);
    m_compareButton = new QPushButton(tr("Compare"), this);
    m_compareButton->setDefault(true);

    m_recursiveCheck = new QCheckBox(tr("Include subfolders"), this);
    m_contentCheck = new QCheckBox(tr("Compare contents"), this);
    m_contentCheck->setToolTip(tr("Read files of the same size and compare them byte for byte, instead of trusting "
                                  "their size and date. Slower."));
    m_hideIdenticalCheck = new QCheckBox(tr("Hide identical"), this);
    m_hideIdenticalCheck->setChecked(true);

    connect(browseAButton, &QPushButton::clicked, this, &FolderCompareDialog::browseA);
    connect(browseBButton, &QPushButton::clicked, this, &FolderCompareDialog::browseB);
    connect(m_compareButton, &QPushButton::clicked, this, &FolderCompareDialog::compare);
    connect(m_hideIdenticalCheck, &QCheckBox::toggled, this, &FolderCompareDialog::applyRowFilter);

    auto *rowA = new QHBoxLayout;
    rowA->addWidget(new QLabel(tr("Folder A:"), this));
    rowA->addWidget(m_folderAEdit, 1);
    rowA->addWidget(browseAButton);

    auto *rowB = new QHBoxLayout;
    rowB->addWidget(new QLabel(tr("Folder B:"), this));
    rowB->addWidget(m_folderBEdit, 1);
    rowB->addWidget(browseBButton);

    auto *optionsRow = new QHBoxLayout;
    optionsRow->addWidget(m_compareButton);
    optionsRow->addWidget(m_recursiveCheck);
    optionsRow->addWidget(m_contentCheck);
    optionsRow->addWidget(m_hideIdenticalCheck);
    optionsRow->addStretch(1);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setWordWrap(true);

    m_resultsTable = new QTableWidget(0, 6, this);
    m_resultsTable->setHorizontalHeaderLabels(
        {tr("Name"), tr("Status"), tr("Size A"), tr("Size B"), tr("Modified A"), tr("Modified B")});
    m_resultsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    // Qt's default sort indicator is column 0 *descending*; start A to Z.
    m_resultsTable->horizontalHeader()->setSortIndicator(0, Qt::AscendingOrder);
    m_resultsTable->setSortingEnabled(true);
    m_resultsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_resultsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_resultsTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_resultsTable->verticalHeader()->setVisible(false);
    connect(m_resultsTable, &QTableWidget::itemSelectionChanged, this, &FolderCompareDialog::updateButtons);

    m_copyToBButton = new QPushButton(tr("Copy Selected to B →"), this);
    m_copyToAButton = new QPushButton(tr("← Copy Selected to A"), this);
    auto *closeButton = new QPushButton(tr("Close"), this);
    connect(m_copyToBButton, &QPushButton::clicked, this, [this] { copySelection(/*toB=*/true); });
    connect(m_copyToAButton, &QPushButton::clicked, this, [this] { copySelection(/*toB=*/false); });
    connect(closeButton, &QPushButton::clicked, this, &QDialog::close);

    auto *syncRow = new QHBoxLayout;
    syncRow->addWidget(m_copyToAButton);
    syncRow->addWidget(m_copyToBButton);
    syncRow->addStretch(1);
    syncRow->addWidget(closeButton);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(rowA);
    layout->addLayout(rowB);
    layout->addLayout(optionsRow);
    layout->addWidget(m_summaryLabel);
    layout->addWidget(m_resultsTable, 1);
    layout->addLayout(syncRow);

    updateButtons();
    if (!folderA.isEmpty() && !folderB.isEmpty())
        compare();
}

FolderCompareDialog::~FolderCompareDialog()
{
    if (m_cancelled)
        m_cancelled->storeRelaxed(1);
}

void FolderCompareDialog::setReadOnlySides(bool readOnlyA, bool readOnlyB)
{
    m_readOnlyPathA = readOnlyA ? folderA() : QString();
    m_readOnlyPathB = readOnlyB ? folderB() : QString();
    updateButtons();
}

QString FolderCompareDialog::folderA() const
{
    return QDir::cleanPath(QDir::fromNativeSeparators(m_folderAEdit->text().trimmed()));
}

QString FolderCompareDialog::folderB() const
{
    return QDir::cleanPath(QDir::fromNativeSeparators(m_folderBEdit->text().trimmed()));
}

void FolderCompareDialog::browseA()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Folder A"), m_folderAEdit->text());
    if (!dir.isEmpty())
        m_folderAEdit->setText(QDir::toNativeSeparators(dir));
}

void FolderCompareDialog::browseB()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Folder B"), m_folderBEdit->text());
    if (!dir.isEmpty())
        m_folderBEdit->setText(QDir::toNativeSeparators(dir));
}

void FolderCompareDialog::setRunning(bool running)
{
    m_running = running;
    m_compareButton->setText(running ? tr("Stop") : tr("Compare"));
    updateButtons();
}

void FolderCompareDialog::compare()
{
    if (m_running) {
        m_cancelled->storeRelaxed(1);
        return;
    }

    const QString a = folderA();
    const QString b = folderB();
    if (!QFileInfo(a).isDir() || !QFileInfo(b).isDir()) {
        m_summaryLabel->setText(tr("Enter two existing folders to compare."));
        return;
    }
    if (FsUtil::sameFileName(a, b)) {
        m_summaryLabel->setText(tr("Folder A and folder B are the same folder."));
        return;
    }

    FolderCompareOptions options;
    options.recursive = m_recursiveCheck->isChecked();
    options.compareContents = m_contentCheck->isChecked();

    m_cancelled = QSharedPointer<QAtomicInt>::create(0);
    const int generation = ++m_generation;
    m_comparedA = a;
    m_comparedB = b;
    m_summaryLabel->setText(tr("Comparing…"));
    setRunning(true);

    auto *task = new FolderCompareTask(a, b, options, m_cancelled);
    connect(task, &FolderCompareTask::finished, this,
            [this, generation](const QVector<FolderCompareEntry> &entries, bool wasCancelled) {
                handleFinished(generation, entries, wasCancelled);
            });
    QThreadPool::globalInstance()->start(task);
}

void FolderCompareDialog::handleFinished(int generation, const QVector<FolderCompareEntry> &entries,
                                         bool wasCancelled)
{
    if (generation != m_generation)
        return;
    m_entries = entries;
    populate();
    setRunning(false);
    if (wasCancelled)
        m_summaryLabel->setText(tr("Stopped: the list below is incomplete."));
}

void FolderCompareDialog::populate()
{
    const QLocale locale = QLocale::system();
    int onlyA = 0, onlyB = 0, different = 0, identical = 0;

    m_resultsTable->setSortingEnabled(false);
    m_resultsTable->clearContents();
    m_resultsTable->setRowCount(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i) {
        const FolderCompareEntry &entry = m_entries.at(i);
        if (entry.onlyInA())
            ++onlyA;
        else if (entry.onlyInB())
            ++onlyB;
        else if (entry.differs())
            ++different;
        else
            ++identical;

        auto *nameItem = new QTableWidgetItem(entry.isDir ? entry.name + QLatin1Char('/') : entry.name);
        // Rows get sorted and hidden; each one remembers which entry it is.
        nameItem->setData(kEntryRole, i);
        m_resultsTable->setItem(i, 0, nameItem);
        m_resultsTable->setItem(i, 1, new QTableWidgetItem(statusText(entry)));
        m_resultsTable->setItem(i, 2, new QTableWidgetItem(entry.inA ? formatSize(entry.sizeA) : QString()));
        m_resultsTable->setItem(i, 3, new QTableWidgetItem(entry.inB ? formatSize(entry.sizeB) : QString()));
        m_resultsTable->setItem(
            i, 4, new QTableWidgetItem(entry.inA ? locale.toString(entry.modifiedA, QLocale::ShortFormat) : QString()));
        m_resultsTable->setItem(
            i, 5, new QTableWidgetItem(entry.inB ? locale.toString(entry.modifiedB, QLocale::ShortFormat) : QString()));
    }
    m_resultsTable->setSortingEnabled(true);
    applyRowFilter();

    m_summaryLabel->setText(tr("%1 only in A, %2 only in B, %3 different, %4 identical.")
                                .arg(onlyA)
                                .arg(onlyB)
                                .arg(different)
                                .arg(identical));
    updateButtons();
}

void FolderCompareDialog::applyRowFilter()
{
    const bool hideIdentical = m_hideIdenticalCheck->isChecked();
    for (int row = 0; row < m_resultsTable->rowCount(); ++row) {
        const QTableWidgetItem *item = m_resultsTable->item(row, 0);
        if (!item)
            continue;
        const FolderCompareEntry &entry = m_entries.at(item->data(kEntryRole).toInt());
        const bool identical = entry.inA && entry.inB && !entry.differs();
        m_resultsTable->setRowHidden(row, hideIdentical && identical);
    }
}

void FolderCompareDialog::updateButtons()
{
    bool anyFromA = false;
    bool anyFromB = false;
    const QList<QTableWidgetItem *> selected = m_resultsTable->selectedItems();
    for (const QTableWidgetItem *item : selected) {
        if (item->column() != 0 || m_resultsTable->isRowHidden(item->row()))
            continue;
        const FolderCompareEntry &entry = m_entries.at(item->data(kEntryRole).toInt());
        if (entry.typeMismatch)
            continue;
        anyFromA = anyFromA || entry.inA;
        anyFromB = anyFromB || entry.inB;
    }
    const bool idle = !m_running && m_pendingCopies == 0;
    m_copyToBButton->setEnabled(idle && anyFromA);
    m_copyToAButton->setEnabled(idle && anyFromB);
}

void FolderCompareDialog::copySelection(bool toB)
{
    // The rows describe the folders that were compared, which the path
    // fields may no longer name.
    const QString sourceRoot = toB ? m_comparedA : m_comparedB;
    const QString destRoot = toB ? m_comparedB : m_comparedA;
    const QString readOnlyPath = toB ? m_readOnlyPathB : m_readOnlyPathA;
    if (!readOnlyPath.isEmpty() && FsUtil::sameFileName(readOnlyPath, destRoot)) {
        QMessageBox::information(this, windowTitle(),
                                 tr("“%1” is open in a pane that is locked read-only, so nothing is copied into it.")
                                     .arg(QDir::toNativeSeparators(destRoot)));
        return;
    }

    // One copy job per destination folder: the entries are relative paths,
    // and a job copies its sources into a single folder.
    QMap<QString, QStringList> sourcesByDestDir;
    QSet<int> seen;
    const QList<QTableWidgetItem *> selected = m_resultsTable->selectedItems();
    for (const QTableWidgetItem *item : selected) {
        if (item->column() != 0 || m_resultsTable->isRowHidden(item->row()))
            continue;
        const int index = item->data(kEntryRole).toInt();
        if (seen.contains(index))
            continue;
        seen.insert(index);
        const FolderCompareEntry &entry = m_entries.at(index);
        if (entry.typeMismatch || !(toB ? entry.inA : entry.inB))
            continue;
        const QString destPath = destRoot + QLatin1Char('/') + entry.name;
        sourcesByDestDir[QFileInfo(destPath).absolutePath()].append(sourceRoot + QLatin1Char('/') + entry.name);
    }
    if (sourcesByDestDir.isEmpty())
        return;

    for (auto it = sourcesByDestDir.constBegin(); it != sourcesByDestDir.constEnd(); ++it) {
        if (!QDir().mkpath(it.key())) {
            QMessageBox::warning(this, windowTitle(),
                                 tr("Could not create the folder “%1”.").arg(QDir::toNativeSeparators(it.key())));
            continue;
        }
        FileOpRequest request;
        request.kind = FileOpKind::Copy;
        request.sourcePaths = it.value();
        request.destDir = it.key();
        request.verify = ViewSettings::instance().verifyAfterCopy();
        FileOpHandle *handle = OpsEngine::instance().submit(request);
        if (!handle)
            continue;
        ++m_pendingCopies;
        new ProgressDialog(tr("Copying"), handle, this);
        connect(handle, &FileOpHandle::finished, this, [this](bool, const QStringList &) {
            // Compare again once the last job is through, so the list
            // shows what is actually there now.
            if (--m_pendingCopies == 0) {
                updateButtons();
                if (!m_running && folderA() == m_comparedA && folderB() == m_comparedB)
                    compare();
            }
        });
    }
    updateButtons();
}
