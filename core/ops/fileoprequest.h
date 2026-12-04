#pragma once

#include <QString>
#include <QStringList>

// Delete moves to the Trash; DeletePermanently removes for good.
enum class FileOpKind { Copy, Move, Delete, DeletePermanently };

// One request submitted to OpsEngine. sourceReadOnly/destReadOnly are
// plain booleans rather than FilePane pointers deliberately: core/ must
// stay UI-agnostic, so the UI layer computes these before submitting and
// OpsEngine::submit() does the actual centralized enforcement 
struct FileOpRequest
{
    FileOpKind kind = FileOpKind::Copy;
    QStringList sourcePaths;
    QString destDir; // Copy/Move only
    bool sourceReadOnly = false;
    // Copy/Move only. A Move is rejected outright; a Copy may only add
    // names that don't exist there yet (conflicts are reported, never
    // overwritten).
    bool destReadOnly = false;
    // Move only: skip the rename fast path and always copy then delete, as
    // a cross-volume move has to. For tests, which can't rely on a second
    // volume being available.
    bool forceCopyThenDelete = false;
    // Copy/Move: after each file is copied, read both sides back and
    // compare them byte for byte. A file that doesn't match is reported as
    // failed, its copy removed, and (for a Move) its original kept.
    bool verify = false;
};
