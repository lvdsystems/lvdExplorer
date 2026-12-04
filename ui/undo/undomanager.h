#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

// Remembers the last copy, move or rename so it can be taken back
// (Edit > Undo). One level deep on purpose: what "undo" would mean several
// operations back, with other programs changing the same folders in
// between, is not something to guess at with people's files.
//
// Only what can be reversed without touching anything else is recorded:
// items that landed on a destination that did not exist before. Items that
// were merged into an existing folder or that replaced an existing file
// are left out, and so is anything deleted (the Trash is the undo for
// that).
class UndoManager : public QObject
{
    Q_OBJECT

public:
    enum class Kind { None, Copy, Move, Rename };

    struct Record
    {
        Kind kind = Kind::None;
        // Index-matched: where each item was, and where it is now.
        QStringList originalPaths;
        QStringList currentPaths;
    };

    static UndoManager &instance();

    void record(Kind kind, const QStringList &originalPaths, const QStringList &currentPaths);
    void clear();

    bool canUndo() const { return m_record.kind != Kind::None; }
    Record lastRecord() const { return m_record; }
    // Menu text, e.g. "Undo Move of 3 Items".
    QString description() const;

    // Hands the record over and forgets it; the caller performs the undo.
    Record take();

signals:
    void changed();

private:
    UndoManager() = default;
    Record m_record;
};
