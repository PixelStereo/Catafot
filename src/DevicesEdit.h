#pragma once
#include "Aliases.h"
#include "Timecodes.h"

#include <QJsonObject>
#include <QUndoCommand>
#include <functional>

// What was made or changed by hand in the devices and the ports, undone as a whole: the registry before and after
class DevicesEdit : public QUndoCommand
{
public:
    struct Snapshot { dev::Devices::State devices; QJsonObject timecodes; bool operator!=(const Snapshot &o) const { return devices != o.devices || timecodes != o.timecodes; } };
    DevicesEdit(dev::Devices &devices, Timecodes &timecodes, Snapshot before, Snapshot after, const QString &text, std::function<void()> done)
        : QUndoCommand(text), m_dev(devices), m_tc(timecodes), m_before(std::move(before)), m_after(std::move(after)), m_done(std::move(done)) {}
    void undo() override { apply(m_before); }
    void redo() override { if (m_first) { m_first = false; return; } apply(m_after); } // pushed once it is done
private:
    void apply(const Snapshot &s) { m_dev.restore(s.devices); m_tc.restore(s.timecodes); m_done(); }
    dev::Devices &m_dev;
    Timecodes &m_tc;
    Snapshot m_before, m_after;
    std::function<void()> m_done;
    bool m_first = true;
};

// A step that is not in the registry (the DMX outputs, the timeline): what it was and what it became, as two functions
class StepEdit : public QUndoCommand
{
public:
    StepEdit(const QString &text, std::function<void()> undo, std::function<void()> redo)
        : QUndoCommand(text), m_undo(std::move(undo)), m_redo(std::move(redo)) {}
    void undo() override { m_undo(); }
    void redo() override { if (m_first) { m_first = false; return; } m_redo(); } // pushed once it is done
private:
    std::function<void()> m_undo, m_redo;
    bool m_first = true;
};
