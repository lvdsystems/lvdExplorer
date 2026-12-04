#pragma once

#include <QWidget>

class QFileSystemModel;
class QTreeView;

// The folder tree sidebar: drives and folders only, loaded lazily as
// branches are opened. Clicking a folder sends the active pane there; the
// tree in turn follows the active pane as it navigates.
class FolderTreePanel : public QWidget
{
    Q_OBJECT

public:
    explicit FolderTreePanel(QWidget *parent = nullptr);

    // Selects and reveals path (the active pane's folder). Ignored for
    // anything that is not a real folder, e.g. a location inside an
    // archive.
    void setCurrentPath(const QString &path);

    QSize minimumSizeHint() const override { return QSize(120, 100); }

signals:
    void folderActivated(const QString &path);

protected:
    void showEvent(QShowEvent *event) override;

private:
    void applyHiddenFilter();

    QFileSystemModel *m_model = nullptr;
    QTreeView *m_view = nullptr;
    QString m_currentPath;
};
