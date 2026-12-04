#include "ui/undo/undomanager.h"

#include <QFileInfo>

UndoManager &UndoManager::instance()
{
    static UndoManager manager;
    return manager;
}

void UndoManager::record(Kind kind, const QStringList &originalPaths, const QStringList &currentPaths)
{
    if (kind == Kind::None || originalPaths.isEmpty() || originalPaths.size() != currentPaths.size())
        return;
    m_record.kind = kind;
    m_record.originalPaths = originalPaths;
    m_record.currentPaths = currentPaths;
    emit changed();
}

void UndoManager::clear()
{
    if (!canUndo())
        return;
    m_record = Record();
    emit changed();
}

UndoManager::Record UndoManager::take()
{
    const Record record = m_record;
    clear();
    return record;
}

QString UndoManager::description() const
{
    const int count = m_record.currentPaths.size();
    const QString single = count == 1 ? QFileInfo(m_record.currentPaths.first()).fileName() : QString();
    switch (m_record.kind) {
    case Kind::Copy:
        return count == 1 ? tr("Undo Copy of “%1”").arg(single) : tr("Undo Copy of %1 Items").arg(count);
    case Kind::Move:
        return count == 1 ? tr("Undo Move of “%1”").arg(single) : tr("Undo Move of %1 Items").arg(count);
    case Kind::Rename:
        return count == 1 ? tr("Undo Rename of “%1”").arg(single) : tr("Undo Rename of %1 Items").arg(count);
    case Kind::None:
        break;
    }
    return tr("Undo");
}
