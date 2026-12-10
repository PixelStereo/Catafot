#pragma once
// The Logs panel: the events of EventLog (OSC, MIDI, keyboard), shown at most 10 times a second whatever the traffic.
// Its rows are a model over the ring, updated by sequence number (added at the end, removed at the start, the last
// one changed when a repeat merged into it): no row rebuilt, no allocation per message. It follows the end only while
// the view is at the end: an operator reading older lines is not pulled down.
#include <QStringList>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <vector>

#include "EventLog.h"
#include "LogModel.h"

class QLabel;
class QPushButton;
class QTableView;

class LogPanel final : public QWidget
{
    Q_OBJECT
public:
    explicit LogPanel(QWidget *parent = nullptr, EventLog *log = nullptr);
    QWidget *side() const { return m_side; } // the channels shown, Clear and what the ring says: for the column beside the table
    void refresh();                                                   // what the ring holds now (the timer does)
    // The names of the devices of a channel's protocol, asked when its button opens: the application's
    std::function<QStringList(int channel)> devices;

private:
    EventLog *m_log;
    QWidget *m_side = nullptr;
    LogModel *m_model = nullptr;
    QTableView *m_view = nullptr;
    QLabel *m_status = nullptr;
    // One button a protocol: its directions, then its devices, switched on and off in the popup it opens
    struct Protocol { QString name; std::vector<int> channels; QPushButton *button; };
    std::vector<Protocol> m_protocols;
    void openFilter(size_t protocol);
    void showState(const Protocol &p);
    QTimer m_timer;
    quint64 m_seen = ~0ull; // the ring's generation shown
};
