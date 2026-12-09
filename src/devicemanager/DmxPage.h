// DMX: the Art-Net and sACN outputs, and the 512 channels of a universe to monitor and to send. What is set by hand on the grid and what a
// host plays (its timeline) are two layers: letting go of one never lets go of the other.
#pragma once
#include "Context.h"

#include <pxs/ChannelGrid.h>
#include <pxs/DmxNet.h>
#include <pxs/DmxOut.h>
#include "DmxInputs.h"
#include "DmxOutputs.h"

#include <QBitArray>
#include <QByteArray>
#include <QList>
#include <QMap>
#include <QWidget>
#include <map>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QSpinBox;
class QStackedWidget;

namespace devman {

class DmxPage : public QWidget
{
    Q_OBJECT
public:
    DmxPage(Context &context, pxs::dmx::Sender &sender);
    ~DmxPage() override;

    QList<pxs::dmx::Output> outputs() const { return m_outputs; }
    void setOutputs(const QList<pxs::dmx::Output> &outputs); // loaded: not a step to undo
    QList<DmxInput> inputs() const { return m_inputList; }   // Art-Net, then sACN
    void setInputs(const QList<DmxInput> &inputs);           // loaded: not a step to undo

    // The host's layer, over what is set by hand: a channel is held, then flush() sends; released, the channel shows what is under it
    void play(int universe, int channel, int value);
    void release(int universe, int channel);
    void flush();
    int level(int universe, int channel) const; // what is sent there; -1: nothing is

    std::function<void(const QString &line)> heard; // what the monitor says, for the host's log

private:
    struct Layer {
        QByteArray levels = QByteArray(512, 0);
        QBitArray held = QBitArray(512);
    };
    Layer merged(int universe) const;
    void submit();
    void show_();
    void startInput(int row);                  // (re)starts what an input hears: 0 Art-Net, 1 sACN
    void joinGroups();                         // the universes the sACN input joins
    QNetworkInterface inputInterface(const QString &address, QString *error) const;
    void checkInterfaces();                    // a cable plugged in is offered, one unplugged is let go
    void setProtocol(int protocol);
    int viewProtocol();                        // the protocol of what is selected: an input, or an output
    pxs::dmx::Monitor &monitor(bool sacn) { return m_monitor[sacn ? 1 : 0]; }
    int universe() const; // the universe on screen as the application numbers it (Art-Net's wire number plus one)
    QString netKey() const;

    Context &m_context;
    pxs::dmx::Sender &m_sender;
    pxs::dmx::Monitor m_monitor[2]; // Art-Net, sACN: one per input, each on its own network card
    DmxOutputs *m_panel;
    DmxInputs *m_in;
    QStackedWidget *m_forms;
    QList<DmxInput> m_inputList;
    pxs::dmx::ChannelGrid *m_grid;
    QList<pxs::dmx::Output> m_outputs;
    std::map<int, Layer> m_hand, m_played;
    bool m_touched = false, m_setting = false;
    QSpinBox *m_universe;
    QCheckBox *m_activeOnly;
    QLabel *m_signal, *m_diag;
    QListWidget *m_sources;
    QString m_error[2];
    int m_listening[2] = {-1, -1}; // the network card each input hears on (its index); -1: none
    int m_viewProtocol = 0, m_shownProtocol = -1;
    bool m_autoSelect = true, m_inShow = false;
    QMap<QString, QByteArray> m_held;
};

} // namespace devman
