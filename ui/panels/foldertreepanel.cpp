#include "ui/panels/foldertreepanel.h"

#include "ui/settings/viewsettings.h"

#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHeaderView>
#include <QTreeView>
#include <QVBoxLayout>

FolderTreePanel::FolderTreePanel(QWidget *parent)
    : QWidget(parent)
{
    m_model = new QFileSystemModel(this);
    // Never let a rename or a drop happen through this tree: it only
    // navigates. All changes go through the panes and OpsEngine.
    m_model->setReadOnly(true);
    applyHiddenFilter();
    m_model->setRootPath(QString());

    m_view = new QTreeView(this);
    m_view->setModel(m_model);
    m_view->setHeaderHidden(true);
    m_view->setUniformRowHeights(true);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    for (int column = 1; column < m_model->columnCount(); ++column)
        m_view->setColumnHidden(column, true);
    // One column that is as wide as its longest visible name, with a
    // horizontal scrollbar, rather than names cut off at the dock's width.
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_view);

    auto activate = [this](const QModelIndex &index) {
        const QString path = m_model->filePath(index);
        if (!path.isEmpty())
            emit folderActivated(path);
    };
    connect(m_view, &QTreeView::clicked, this, activate);
    connect(m_view, &QTreeView::activated, this, activate);
    connect(&ViewSettings::instance(), &ViewSettings::changed, this, &FolderTreePanel::applyHiddenFilter);
}

void FolderTreePanel::applyHiddenFilter()
{
    QDir::Filters filters = QDir::Dirs | QDir::Drives | QDir::NoDotAndDotDot;
    if (ViewSettings::instance().showHidden())
        filters |= QDir::Hidden | QDir::System;
    if (m_model->filter() != filters)
        m_model->setFilter(filters);
}

void FolderTreePanel::setCurrentPath(const QString &path)
{
    m_currentPath = path;
    // A hidden dock doesn't make the model load every folder the user
    // walks through; showEvent() catches up.
    if (!isVisible() || path.isEmpty() || !QFileInfo(path).isDir())
        return;

    const QModelIndex index = m_model->index(path);
    if (!index.isValid() || index == m_view->currentIndex())
        return;
    m_view->setCurrentIndex(index);
    m_view->scrollTo(index); // also expands the branches leading to it
}

void FolderTreePanel::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    setCurrentPath(m_currentPath);
}
