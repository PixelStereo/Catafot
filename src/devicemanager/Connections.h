// Where an OSC or MIDI device is connected in one direction: one line a connection, edited in place. Changing a line connects this device
// elsewhere; when others are still on the port it left, one button takes them along. "Add" connects it to one more port.
#pragma once
#include "Context.h"

#include <QWidget>
#include <functional>
#include <vector>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace devman {

class Connections : public QWidget
{
    Q_OBJECT
public:
    Connections(Context &context, quint64 device, Direction direction, QWidget *parent = nullptr);

    void refresh(); // from the devices: the lines are made again when what they offer changed, else only their state is

    // As the lines do: for a host or a test
    bool add();
    bool reconnect(const Patch &from, const Endpoint &to);
    bool remove(const Patch &patch);
    void moveOthers(); // the offer, taken
    bool offering() const { return m_from != 0; }

private:
    std::vector<Patch> patches() const;
    std::vector<const Device *> leftBehind(quint64 endpoint) const; // the others still connected to it in this direction
    std::vector<Endpoint> midiChoices() const;
    QString structure() const;
    void updateAdd(); // "+ Add" is there while there is a port left to add
    void build();
    void buildLine(const Patch &patch, const std::vector<Endpoint> &choices);
    void updateStates();
    void later(); // refresh once the widget that asks is done with its signal
    void defer(std::function<void()> action); // what a line asks for, once its widget is done with its signal

    Context &m_context;
    quint64 m_device;
    Direction m_direction;
    QVBoxLayout *m_lines = nullptr;
    QPushButton *m_add = nullptr;
    mutable bool m_canAdd = true; // a port is left that this device is not on yet (set by structure())
    QWidget *m_body = nullptr;
    QString m_structure;
    struct Line {
        quint64 endpoint;
        QLabel *dot, *state;
        QPushButton *retry;
    };
    std::vector<Line> m_states;
    quint64 m_from = 0, m_to = 0; // the offer: the port left behind, where this device went
    QString m_problem;
    bool m_building = false, m_again = false; // a refresh asked while the lines are being made waits for them
};

} // namespace devman
