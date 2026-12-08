#include "History.h"

#include <QUndoCommand>

namespace devman {

// Pushed once its change is done: the first redo does nothing
class History::Command : public QUndoCommand
{
public:
    Command(History *history, const QString &text, std::function<void()> undo, std::function<void()> redo)
        : QUndoCommand(text), m_history(history), m_undo(std::move(undo)), m_redo(std::move(redo)) {}
    void undo() override { m_history->run(m_undo); }
    void redo() override
    {
        if (m_first) { m_first = false; return; }
        m_history->run(m_redo);
    }

private:
    History *m_history;
    std::function<void()> m_undo, m_redo;
    bool m_first = true;
};

History::Snapshot History::take() const
{
    Snapshot s{m_devices.state(), {}};
    for (const State &state : m_states) s.states.push_back(state.take());
    return s;
}

void History::put(const Snapshot &s)
{
    m_devices.restore(s.devices);
    for (size_t i = 0; i < m_states.size() && i < s.states.size(); ++i) m_states[i].put(s.states[i]);
}

void History::run(const std::function<void()> &apply)
{
    m_restoring = true;
    apply();
    m_restoring = false;
    emit restored();
    emit changed();
}

void History::edit(const QString &what, const std::function<void()> &change)
{
    if (m_editing || m_restoring) return change();
    m_editing = true;
    const Snapshot before = take();
    change();
    m_editing = false;
    const Snapshot after = take();
    if (!(before != after)) return;
    m_stack.push(new Command(this, what, [this, before] { put(before); }, [this, after] { put(after); }));
    emit changed();
}

void History::step(const QString &what, std::function<void()> undo, std::function<void()> redo)
{
    if (m_restoring) return;
    m_stack.push(new Command(this, what, std::move(undo), std::move(redo)));
    emit changed();
}

} // namespace devman
