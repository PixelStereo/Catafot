// One undo stack for everything the manager changes: each action of the user is one step. A step keeps the devices and the ports before
// and after it, with whatever else the host or a page keeps beside them (the settings of the timecodes), registered with addState.
#pragma once
#include <pxs/Devices.h>

#include <QJsonObject>
#include <QObject>
#include <QUndoStack>
#include <functional>
#include <vector>

namespace devman {

class History : public QObject
{
    Q_OBJECT
public:
    struct State {
        std::function<QJsonObject()> take;
        std::function<void(const QJsonObject &)> put;
    };

    explicit History(pxs::devices::Devices &devices, QObject *parent = nullptr) : QObject(parent), m_devices(devices) {}

    void addState(State state) { m_states.push_back(std::move(state)); }
    // One step: what `change` did to the devices, the ports and the registered states, named `what`. Nested calls are part of it
    void edit(const QString &what, const std::function<void()> &change);
    // A step of its own for what is kept elsewhere (the DMX outputs, a timeline): already done, with how to undo and redo it
    void step(const QString &what, std::function<void()> undo, std::function<void()> redo);
    bool restoring() const { return m_restoring; } // inside an undo or a redo: nothing is to be recorded
    QUndoStack &stack() { return m_stack; }

signals:
    void changed();  // something was done, undone or redone: to be saved
    void restored(); // undone or redone: what shows the devices makes itself again

private:
    struct Snapshot {
        pxs::devices::Devices::State devices;
        std::vector<QJsonObject> states;
        bool operator!=(const Snapshot &o) const { return devices != o.devices || states != o.states; }
    };
    Snapshot take() const;
    void put(const Snapshot &snapshot);
    class Command;
    void run(const std::function<void()> &apply);

    pxs::devices::Devices &m_devices;
    std::vector<State> m_states;
    QUndoStack m_stack;
    bool m_editing = false, m_restoring = false;
};

} // namespace devman
