// A very simple timeline that sends: each line is a MIDI or OSC message (Messages.h) to a port of the Device Manager, at a
// time, once or over a length, its value going from one number to another. Every message sent is a line of the Log.
#pragma once
#include "Common.h"
#include "Messages.h"

#include <pxs/Devices.h>
#include <pxs/Midi.h>

#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QHostAddress>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QUdpSocket>
#include <QVBoxLayout>
#include <map>

class Timeline : public QWidget
{
public:
    struct Event {
        double at = 0, length = 0; // seconds
        quint64 port = 0;          // an endpoint of the devices (MIDI or OSC)
        QString channels = QStringLiteral("1"), message = QStringLiteral("cc 1");
        double from = 127, to = 127;
        double sent = std::nan(""); // the last value sent while playing
        bool started = false, ended = false;
    };
    std::function<void()> changed; // what is to be saved
    std::function<bool(pxs::devices::Kind)> muted; // a protocol that is muted is not sent to

    explicit Timeline(pxs::devices::Devices &devices) : m_dev(devices)
    {
        auto *v = new QVBoxLayout(this);
        auto *bar = new QHBoxLayout;
        m_play = new QPushButton(tr("Play"));
        m_play->setCheckable(true);
        m_loop = new QCheckBox(tr("Loop"));
        auto *add = new QPushButton(tr("Add"));
        auto *remove = new QPushButton(tr("Remove"));
        auto *now = new QPushButton(tr("Send now"));
        now->setToolTip(tr("Sends the selected line once, with its first value (a note is released half a second later)"));
        m_position = new QLabel(QStringLiteral("0.00 s"));
        for (QWidget *w : {static_cast<QWidget *>(m_play), static_cast<QWidget *>(m_loop), static_cast<QWidget *>(add), static_cast<QWidget *>(remove), static_cast<QWidget *>(now)}) bar->addWidget(w);
        bar->addStretch(1);
        bar->addWidget(m_position);
        m_table = new QTableWidget(0, 7);
        m_table->setHorizontalHeaderLabels({tr("At (s)"), tr("Length (s)"), tr("To"), tr("Channels"), tr("Message"), tr("Value"), tr("End value")});
        m_table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
        m_table->setColumnWidth(2, 180);
        m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
        auto *help = new QLabel(tr("MIDI: note 60 · off 60 · cc 74 · pc · bend · pressure · poly 60 · mtc · songpos · songselect · tune · clock · start · continue · stop · sensing · reset · sysex 7E 7F 06 01 · raw 90 3C 64. Channels: 1,3,5-8 or all.\n"
                                   "OSC: /address then arguments: i: h: f: d: s: S: b: t: c: r: m: T F N I [ ]. $ is the value of the moment."));
        help->setWordWrap(true);
        m_problem = new QLabel;
        m_problem->setWordWrap(true);
        v->addLayout(bar);
        v->addWidget(m_table, 1);
        v->addWidget(help);
        v->addWidget(m_problem);

        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(10);
        connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
        connect(m_play, &QPushButton::toggled, this, [this](bool on) { on ? play() : stop(); });
        connect(m_loop, &QCheckBox::toggled, this, [this] { save(); });
        connect(add, &QPushButton::clicked, this, [this] {
            Event e;
            if (!m_events.empty()) { e = m_events.back(); e.at += std::max(1.0, e.length); }
            else
                for (const auto *p : m_dev.endpoints())
                    if (p->kind == pxs::devices::Kind::Midi && !e.port) e.port = p->id;
            m_events.push_back(e);
            rebuild();
            save();
        });
        connect(remove, &QPushButton::clicked, this, [this] {
            const int row = m_table->currentRow();
            if (row < 0 || row >= int(m_events.size())) return;
            release();
            m_events.erase(m_events.begin() + row);
            rebuild();
            save();
        });
        connect(now, &QPushButton::clicked, this, [this] {
            const int row = m_table->currentRow();
            if (row < 0 || row >= int(m_events.size())) return;
            const Event e = m_events[size_t(row)];
            send(e, e.message, e.from);
            if (isNote(e)) QTimer::singleShot(500, this, [this, e] { send(e, noteOff(e), 0); });
        });
        connect(m_table, &QTableWidget::cellChanged, this, [this](int row, int column) {
            if (row < 0 || row >= int(m_events.size())) return;
            Event &e = m_events[size_t(row)];
            const QString text = m_table->item(row, column)->text();
            bool ok = false;
            const double number = text.toDouble(&ok);
            if (column == 0 && ok) e.at = std::max(0.0, number);
            if (column == 1 && ok) e.length = std::max(0.0, number);
            if (column == 3) e.channels = text;
            if (column == 4) e.message = text;
            if (column == 5 && ok) e.from = number;
            if (column == 6 && ok) e.to = number;
            save();
        });
        connect(&m_dev, &pxs::devices::Devices::changed, this, [this] { listPorts(); });
    }

    QJsonObject toJson() const
    {
        QJsonArray events;
        for (const Event &e : m_events)
            events.append(QJsonObject{{"at", e.at}, {"length", e.length}, {"port", qint64(e.port)}, {"channels", e.channels}, {"message", e.message}, {"from", e.from}, {"to", e.to}});
        return QJsonObject{{"loop", m_loop->isChecked()}, {"events", events}};
    }
    void fromJson(const QJsonObject &o)
    {
        m_events.clear();
        for (const auto &v : o.value("events").toArray()) {
            const QJsonObject j = v.toObject();
            Event e;
            e.at = j.value("at").toDouble();
            e.length = j.value("length").toDouble();
            e.port = quint64(j.value("port").toInteger());
            e.channels = j.value("channels").toString();
            e.message = j.value("message").toString();
            e.from = j.value("from").toDouble();
            e.to = j.value("to").toDouble();
            m_events.push_back(e);
        }
        const QSignalBlocker block(m_loop);
        m_loop->setChecked(o.value("loop").toBool());
        rebuild();
    }

private:
    void save() { if (changed) changed(); }
    static bool isOsc(const Event &e) { return e.message.trimmed().startsWith(QLatin1Char('/')); }
    static bool isNote(const Event &e) { return e.message.simplified().startsWith(QLatin1String("note "), Qt::CaseInsensitive); }
    static double lengthOf(const Event &e) { return e.length > 0 || !isNote(e) ? e.length : 0.1; } // a note is always released
    static QString noteOff(const Event &e) { return QStringLiteral("off ") + e.message.simplified().section(QLatin1Char(' '), 1, 1); }

    void rebuild()
    {
        const QSignalBlocker block(m_table);
        m_table->setRowCount(int(m_events.size()));
        for (int row = 0; row < int(m_events.size()); ++row) {
            const Event &e = m_events[size_t(row)];
            const QString cells[] = {QString::number(e.at), QString::number(e.length), QString(), e.channels, e.message, QString::number(e.from), QString::number(e.to)};
            for (int c = 0; c < 7; ++c)
                if (c != 2) m_table->setItem(row, c, new QTableWidgetItem(cells[c]));
            auto *port = new QComboBox;
            connect(port, &QComboBox::activated, this, [this, row, port] {
                if (row < int(m_events.size())) { m_events[size_t(row)].port = port->currentData().toULongLong(); save(); }
            });
            m_table->setCellWidget(row, 2, port);
        }
        listPorts();
    }
    void listPorts()
    {
        for (int row = 0; row < m_table->rowCount() && row < int(m_events.size()); ++row) {
            auto *port = qobject_cast<QComboBox *>(m_table->cellWidget(row, 2));
            if (!port) continue;
            const QSignalBlocker block(port);
            port->clear();
            port->addItem(tr("No port"), qulonglong(0));
            for (const auto *p : m_dev.endpoints()) {
                if (p->kind == pxs::devices::Kind::Midi) port->addItem(tr("MIDI · %1").arg(QString::fromStdString(p->name)), qulonglong(p->id));
                if (p->kind == pxs::devices::Kind::Osc) port->addItem(tr("OSC · %1 %2:%3").arg(QString::fromStdString(p->name), QString::fromStdString(p->host)).arg(p->port), qulonglong(p->id));
            }
            port->setCurrentIndex(std::max(0, port->findData(qulonglong(m_events[size_t(row)].port))));
        }
    }

    void send(const Event &e, const QString &message, double value)
    {
        const auto problem = [this](const QString &why) { m_problem->setText(why); };
        const auto *p = m_dev.endpoint(e.port);
        if (!p) return problem(tr("%1: no port chosen").arg(message));
        if (muted && muted(p->kind)) return problem(tr("%1 is muted").arg(p->kind == pxs::devices::Kind::Osc ? QStringLiteral("OSC") : QStringLiteral("MIDI")));
        QString error;
        if (message.trimmed().startsWith(QLatin1Char('/'))) {
            if (p->kind != pxs::devices::Kind::Osc) return problem(tr("%1: choose an OSC port").arg(message));
            QString shown;
            const QByteArray packet = oscPacket(message, value, &shown, &error);
            if (packet.isEmpty()) return problem(error);
            const QString host = QString::fromStdString(p->host);
            QHostAddress address(host);
            if (address.isNull()) {
                if (!m_hosts.count(host))
                    for (const auto &a : QHostInfo::fromName(host).addresses())
                        if (a.protocol() == QAbstractSocket::IPv4Protocol) { m_hosts[host] = a; break; }
                address = m_hosts[host];
            }
            if (m_socket.writeDatagram(packet, address, quint16(p->port)) < 0) return problem(m_socket.errorString());
            logEvent(EventLog::OscOut, [&] { return QStringLiteral("%1:%2 %3").arg(host).arg(p->port).arg(shown); });
        } else {
            if (p->kind != pxs::devices::Kind::Midi) return problem(tr("%1: choose a MIDI port").arg(message));
            const auto messages = midiMessages(message, midiChannels(e.channels), value, &error);
            if (messages.empty()) return problem(error);
            QString to;
            std::shared_ptr<pxs::midi::Output> out;
            if (p->isVirtual()) {
                to = QString::fromStdString(pxs::core::device::virtualPortName(*p, pxs::devices::Direction::Out));
                out = m_outputs[to]; // asked for once: opening takes the lock of the ports, which a port being made holds
                if (!out) {
                    out = pxs::midi::virtualOutput(to, &error);
                    m_outputs[to] = out;
                }
            } else {
                to = QString::fromStdString(p->midiPort);
                if (to.isEmpty()) to = pxs::midi::outputNames().value(0);
                out = m_outputs[to];
                if (!out) {
                    out = std::make_shared<pxs::midi::Output>();
                    if (out->open(to, &error)) m_outputs[to] = out;
                    else out.reset();
                }
            }
            if (!out) return problem(error);
            for (const MidiBytes &bytes : messages) {
                out->send(bytes);
                logEvent(EventLog::MidiOut, [&] { return to + QStringLiteral(" · ") + midiText(bytes.data(), bytes.size()); });
            }
        }
        m_problem->clear();
    }

    void rewind()
    {
        for (Event &e : m_events) {
            e.started = e.ended = false;
            e.sent = std::nan("");
        }
        m_clock.restart();
    }
    void release() // the notes still held
    {
        for (Event &e : m_events)
            if (e.started && !e.ended && isNote(e)) {
                e.ended = true;
                send(e, noteOff(e), 0);
            }
    }
    void play()
    {
        rewind();
        m_play->setText(tr("Stop"));
        m_timer.start();
        tick();
    }
    void stop()
    {
        m_timer.stop();
        release();
        const QSignalBlocker block(m_play);
        m_play->setChecked(false);
        m_play->setText(tr("Play"));
    }
    void tick()
    {
        if (m_ticking) return; // opening a MIDI port runs the event loop
        m_ticking = true;
        const double now = double(m_clock.nsecsElapsed()) * 1e-9;
        m_position->setText(QStringLiteral("%1 s").arg(now, 0, 'f', 2));
        bool over = true;
        for (size_t i = 0; i < m_events.size(); ++i) {
            Event &e = m_events[i];
            if (e.ended) continue;
            if (now < e.at) { over = false; continue; }
            const double length = lengthOf(e);
            const double part = length > 0 ? std::min(1.0, (now - e.at) / length) : 1.0;
            const bool last = part >= 1.0;
            if (isNote(e)) { // on at its start, off at its end
                if (!e.started) send(e, e.message, e.from);
                if (last) send(e, noteOff(e), 0);
            } else {
                const bool moves = e.length > 0 && e.from != e.to && (isOsc(e) ? e.message.contains(QLatin1Char('$')) : true);
                double value = moves ? e.from + (e.to - e.from) * part : e.from;
                if (!isOsc(e)) value = std::round(value);
                // 40 values a second at most, each new one once
                const bool due = !e.started || last || m_clock.elapsed() - m_stepped[i] >= 25;
                if ((!e.started || moves) && due && !(value == e.sent)) {
                    send(e, e.message, value);
                    e.sent = value;
                    m_stepped[i] = m_clock.elapsed();
                }
            }
            e.started = true;
            e.ended = last;
            if (!last) over = false;
        }
        m_ticking = false;
        if (!over) return;
        if (!m_loop->isChecked()) return stop();
        double length = 0;
        for (const Event &e : m_events) length = std::max(length, e.at + lengthOf(e));
        if (length > 0) rewind();
        else stop();
    }

    pxs::devices::Devices &m_dev;
    std::vector<Event> m_events;
    std::map<size_t, qint64> m_stepped;
    std::map<QString, std::shared_ptr<pxs::midi::Output>> m_outputs;
    std::map<QString, QHostAddress> m_hosts;
    QUdpSocket m_socket;
    QTimer m_timer;
    QElapsedTimer m_clock;
    QTableWidget *m_table = nullptr;
    QPushButton *m_play = nullptr;
    QCheckBox *m_loop = nullptr;
    QLabel *m_position = nullptr, *m_problem = nullptr;
    bool m_ticking = false;
};
