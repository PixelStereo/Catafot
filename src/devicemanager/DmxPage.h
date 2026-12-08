// DMX: the Art-Net and sACN outputs, and the 512 channels of a universe to monitor and to send. What is set by hand on the grid and what a
// host plays (its timeline) are two layers: letting go of one never lets go of the other.
#pragma once
#include "Context.h"

#include <pxs/ChannelGrid.h>
#include <pxs/DmxNet.h>
#include <pxs/DmxOut.h>
#include <pxs/OutputsPanel.h>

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

namespace devman {

class DmxPage : public QWidget
{
    Q_OBJECT
public:
    DmxPage(Context &context, pxs::dmx::Sender &sender);
    ~DmxPage() override;

    QList<pxs::dmx::Output> outputs() const { return m_outputs; }
    void setOutputs(const QList<pxs::dmx::Output> &outputs); // loaded: not a step to undo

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
    void listen();
    void join();
    void setProtocol(int protocol);
    bool fillInterfaces();
    int universe() const; // the universe on screen as the application numbers it (Art-Net's wire number plus one)
    QString netKey() const;

    Context &m_context;
    pxs::dmx::Sender &m_sender;
    pxs::dmx::Monitor m_monitor;
    pxs::dmx::OutputsPanel *m_panel;
    pxs::dmx::ChannelGrid *m_grid;
    QList<pxs::dmx::Output> m_outputs;
    std::map<int, Layer> m_hand, m_played;
    bool m_touched = false, m_setting = false;
    QComboBox *m_iface, *m_proto, *m_mode;
    QSpinBox *m_universe;
    QCheckBox *m_listen, *m_activeOnly;
    QLabel *m_signal, *m_diag;
    QListWidget *m_sources;
    QString m_error;
    bool m_autoSelect = true;
    QMap<QString, int> m_modes;
    QMap<QString, QByteArray> m_held;
};

} // namespace devman
