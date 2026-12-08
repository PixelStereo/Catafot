// The timeline of pxs-qt (its editor: keys or a wave on each track, its transport) driving what a track is aimed at:
//  - a MIDI port: a channel, and a control change, the pitch bend, the pressure, a program change, or a note (flags only);
//  - an OSC port: an address, over the range typed (a float);
//  - the DMX: a channel of a universe (0 to 255), taken as the grid does (the channel is ours until it is let go).
// A track says which in two words, as the timelines of pxs-qt do: its holder (the port of the Device Manager, 0 for the DMX) and its
// path: "ch3/cc/74", "ch1/bend", "ch1/pressure", "ch1/program", "ch1/note/60", "/an/address", "dmx/1/12". Every message sent is a line of the Log.
#pragma once
#include "Common.h"
#include "Messages.h"

#include <AnimPlayer.h>
#include <pxs/Devices.h>
#include <pxs/Midi.h>
#include <pxs/TimelineEditor.h>
#include <pxs/TimelineHost.h>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QUdpSocket>
#include <QVBoxLayout>
#include <map>
#include <set>

namespace timelinepath {
inline QString midi(int channel, const QString &what, int number = -1)
{
    return QStringLiteral("ch%1/%2").arg(channel).arg(what) + (number >= 0 ? QStringLiteral("/%1").arg(number) : QString());
}
inline QString dmx(int universe, int channel) { return QStringLiteral("dmx/%1/%2").arg(universe).arg(channel); }

struct Midi {
    int channel = 1;
    QString what = QStringLiteral("cc"); // cc, bend, pressure, program, note
    int number = 1;
};
inline bool parseMidi(const QString &path, Midi *m)
{
    const QStringList p = path.split(QLatin1Char('/'));
    if (p.size() < 2 || !p[0].startsWith(QLatin1String("ch"))) return false;
    bool ok = false;
    m->channel = std::clamp(p[0].mid(2).toInt(&ok), 1, 16);
    if (!ok) return false;
    m->what = p[1];
    m->number = p.size() > 2 ? std::clamp(p[2].toInt(), 0, 127) : 0;
    return m->what == QLatin1String("cc") || m->what == QLatin1String("bend") || m->what == QLatin1String("pressure") || m->what == QLatin1String("program") || m->what == QLatin1String("note");
}
inline bool parseDmx(const QString &path, int *universe, int *channel)
{
    const QStringList p = path.split(QLatin1Char('/'));
    if (p.size() != 3 || p[0] != QLatin1String("dmx")) return false;
    *universe = p[1].toInt();
    *channel = p[2].toInt();
    return *universe >= 1 && *channel >= 1 && *channel <= 512;
}
// The range of a number before anyone chose one: a control change 0..127, the bend 0..16383 (centre 8192), a DMX channel 0..255
inline std::pair<double, double> defaultRange(const QString &path)
{
    Midi m;
    int u, c;
    if (parseDmx(path, &u, &c)) return {0, 255};
    if (parseMidi(path, &m)) return m.what == QLatin1String("bend") ? std::pair<double, double>{0, 16383} : std::pair<double, double>{0, 127};
    return {0, 1};
}
} // namespace timelinepath

class Timeline : public QWidget
{
public:
    std::function<void()> changed;                 // what is to be saved
    std::function<bool(pxs::devices::Kind)> muted; // a protocol that is muted is not sent to
    // The DMX: a channel is set (the grid's levels, the channel is ours), then once a step it is all sent; or a channel is let go
    std::function<void(int universe, int channel, int value)> dmx;
    std::function<void()> dmxDone;
    std::function<void(int universe, int channel)> dmxRelease;

    explicit Timeline(pxs::devices::Devices &devices) : m_dev(devices), m_host(this), m_sink(this)
    {
        m_anim.id = 1;
        m_anim.name = QStringLiteral("Timeline");
        auto *v = new QVBoxLayout(this);
        v->setContentsMargins(0, 0, 0, 0);
        m_view = new View(this);
        m_view->reload();
        m_view->addOverlayControls();
        m_problem = new QLabel;
        m_problem->setWordWrap(true);
        v->addWidget(m_view, 1);
        v->addWidget(m_problem);
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(10);
        connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
        m_clock.start();
        m_timer.start();
        connect(&m_dev, &pxs::devices::Devices::changed, this, [this] { m_view->reload(); });
    }

    QJsonObject toJson() const
    {
        QJsonArray ranges;
        for (const auto &[key, r] : m_host.ranges)
            if (usedBy(key.first, key.second))
                ranges.append(QJsonObject{{"holder", double(key.first)}, {"path", key.second}, {"min", r.first}, {"max", r.second}});
        return QJsonObject{{"timeline", animationDefinitionToJson(m_anim)}, {"ranges", ranges}};
    }
    void fromJson(const QJsonObject &o)
    {
        stopAll();
        m_host.ranges.clear();
        for (const auto &v : o.value("ranges").toArray()) {
            const QJsonObject r = v.toObject();
            m_host.ranges[{quint64(r.value("holder").toDouble()), r.value("path").toString()}] = {r.value("min").toDouble(), r.value("max").toDouble(1)};
        }
        Animation fresh;
        fresh.id = 1;
        fresh.name = QStringLiteral("Timeline");
        if (const auto loaded = animationDefinitionFromJson(o.value("timeline").toObject())) fresh = *loaded;
        m_anim = fresh;
        m_view->reload();
    }
    void transport(AnimAction action, double time = 0) { control(action, time); } // the buttons of the editor do the same
    int trackCount() const { return int(m_anim.tracks.size()); }
    const Animation &animation() const { return m_anim; }

private:
    // ---- what a track can be aimed at, as the editor asks
    struct Host : TimelineHost {
        explicit Host(Timeline *t) : tl(t) {}
        Timeline *tl;
        std::map<std::pair<quint64, QString>, std::pair<double, double>> ranges; // typed: an OSC address's (the others have theirs)
        std::vector<ParamInfo> animatableParams(quint64) const override { return {}; } // the target is chosen in the track's own line
        bool animParamValue(quint64, const QString &, double *) const override { return false; }
        std::optional<std::pair<double, double>> externalAnimationRange(quint64 holder, const QString &path) const override { return range(holder, path); }
        std::pair<double, double> range(quint64 holder, const QString &path) const
        {
            const auto it = ranges.find({holder, path});
            return it != ranges.end() ? it->second : timelinepath::defaultRange(path);
        }
        // A note is sent once (flags), a program is not interpolated: every number between two programs would be one more change
        TrackModes trackModes(quint64, const QString &path) const override
        {
            timelinepath::Midi m;
            if (!timelinepath::parseMidi(path, &m)) return {};
            if (m.what == QLatin1String("note")) return {false, false};
            return {m.what != QLatin1String("program"), true};
        }
        // A flag sets a number (a note's velocity)
        bool parameterInfo(quint64 holder, const QString &path, ParamInfo *info) const override
        {
            const auto r = range(holder, path);
            info->path = path;
            info->label = path;
            info->type = ParamInfo::Type::Float;
            info->min = info->lo = r.first;
            info->max = info->hi = r.second;
            return true;
        }
    };
    bool usedBy(quint64 holder, const QString &path) const
    {
        for (const auto &t : m_anim.tracks)
            if (t.layer == holder && t.param == path) return true;
        return false;
    }

    // ---- where the values go
    struct Sink : AnimSink {
        explicit Sink(Timeline *t) : tl(t) {}
        Timeline *tl;
        bool setNumber(quint64 holder, const QString &path, double value) override { return tl->put(holder, path, value, false); }
        bool setColor(quint64, const QString &, const std::array<double, 3> &) override { return false; }
        bool setPoint(quint64, const QString &, double, double) override { return false; }
        bool setEvent(quint64 holder, const QString &path, const pxs::core::timeline::Key &key) override
        {
            return tl->put(holder, path, key.v, true);
        }
    };

    static QString oscLine(const QString &address) { return address + QStringLiteral(" f:$"); }

    // One value to its target; false when nothing was sent. `event`: a flag (a note is on, then off 100 ms later) and not a value of a lane
    bool put(quint64 holder, const QString &path, double value, bool event)
    {
        const auto problem = [this](const QString &why) { m_problem->setText(why); return false; };
        int universe = 0, channel = 0;
        if (!holder) {
            if (!timelinepath::parseDmx(path, &universe, &channel)) return problem(tr("%1: not a DMX channel").arg(path));
            if (muted && muted(pxs::devices::Kind::Dmx)) return problem(tr("DMX is muted"));
            const int level = std::clamp(int(std::lround(value)), 0, 255);
            if (!event && m_last.count({holder, path}) && m_last[{holder, path}] == level) return false;
            m_last[{holder, path}] = level;
            if (dmx) dmx(universe, channel, level);
            m_held.insert({universe, channel});
            return true;
        }
        const auto *p = m_dev.endpoint(holder);
        if (!p) return problem(tr("%1: its port is gone").arg(path));
        if (muted && muted(p->kind)) return problem(tr("%1 is muted").arg(p->kind == pxs::devices::Kind::Osc ? QStringLiteral("OSC") : QStringLiteral("MIDI")));
        QString error;
        if (p->kind == pxs::devices::Kind::Osc) {
            const double rounded = value;
            if (!event && m_lastReal.count({holder, path}) && m_lastReal[{holder, path}] == rounded) return false;
            m_lastReal[{holder, path}] = rounded;
            QString shown;
            const QByteArray packet = oscPacket(oscLine(path), value, &shown, &error);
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
            m_problem->clear();
            return true;
        }
        timelinepath::Midi m;
        if (!timelinepath::parseMidi(path, &m)) return problem(tr("%1: not a MIDI target").arg(path));
        if (!event && m.what == QLatin1String("note")) return problem(tr("%1: a note is sent by flags, uncheck Interpolate and Hold").arg(path));
        const int level = std::lround(value);
        if (!event && m.what != QLatin1String("note") && m_last.count({holder, path}) && m_last[{holder, path}] == level) return false;
        m_last[{holder, path}] = level;
        const QString line = m.what == QLatin1String("cc") ? QStringLiteral("cc %1").arg(m.number)
            : m.what == QLatin1String("program") ? QStringLiteral("pc")
            : m.what == QLatin1String("note") ? QStringLiteral("note %1").arg(m.number)
            : m.what; // bend, pressure
        const bool ok = sendMidi(*p, line, m.channel, m.what == QLatin1String("note") && value <= 0 ? 100 : value);
        if (ok && m.what == QLatin1String("note"))
            QTimer::singleShot(100, this, [this, holder, m] { // released: a flag has no length
                if (const auto *q = m_dev.endpoint(holder)) sendMidi(*q, QStringLiteral("off %1").arg(m.number), m.channel, 0);
            });
        return ok;
    }
    bool sendMidi(const pxs::devices::Endpoint &p, const QString &line, int channel, double value)
    {
        QString error;
        const auto messages = midiMessages(line, {channel}, value, &error);
        if (messages.empty()) { m_problem->setText(error); return false; }
        QString to;
        std::shared_ptr<pxs::midi::Output> out;
        if (p.isVirtual()) {
            to = QString::fromStdString(pxs::core::device::virtualPortName(p, pxs::devices::Direction::Out));
            out = m_outputs[to]; // asked for once: opening takes the lock of the ports, which a port being made holds
            if (!out) {
                out = pxs::midi::virtualOutput(to, &error);
                m_outputs[to] = out;
            }
        } else {
            to = QString::fromStdString(p.midiPort);
            if (to.isEmpty()) to = pxs::midi::outputNames().value(0);
            out = m_outputs[to];
            if (!out) {
                out = std::make_shared<pxs::midi::Output>();
                if (out->open(to, &error)) m_outputs[to] = out;
                else out.reset();
            }
        }
        if (!out) { m_problem->setText(error); return false; }
        for (const MidiBytes &bytes : messages) {
            out->send(bytes);
            logEvent(EventLog::MidiOut, [&] { return to + QStringLiteral(" · ") + midiText(bytes.data(), bytes.size()); });
        }
        m_problem->clear();
        return true;
    }

    // ---- the transport: the clock is ours (10 ms), the values go through the sink
    void tick()
    {
        if (m_ticking) return; // opening a MIDI port runs the event loop
        m_ticking = true;
        const double dt = double(m_clock.nsecsElapsed()) * 1e-9;
        m_clock.restart();
        if (m_anim.state == AnimState::Playing) {
            m_player.advance(m_anim, dt, m_sink);
            if (dmxDone) dmxDone();
        }
        if (m_anim.state == AnimState::Stopped && !m_held.empty()) releaseDmx();
        if (++m_beat % 3 == 0) m_view->poll();
        m_ticking = false;
    }
    void releaseDmx()
    {
        for (const auto &[u, c] : m_held)
            if (dmxRelease) dmxRelease(u, c);
        m_held.clear();
        if (dmxDone) dmxDone();
    }
    void stopAll()
    {
        m_anim.control(AnimAction::Stop);
        m_last.clear();
        m_lastReal.clear();
        releaseDmx();
    }
    void control(AnimAction action, double time)
    {
        if (action == AnimAction::Play || action == AnimAction::Rewind || action == AnimAction::Stop) { m_last.clear(); m_lastReal.clear(); }
        m_player.control(m_anim, action, time, m_anim.loop, m_anim.repeat, m_sink);
        if (dmxDone) dmxDone();
    }
    void store(const Animation &after)
    {
        const bool loopChanged = after.loop != m_anim.loop || after.repeat != m_anim.repeat;
        m_anim.name = after.name;
        m_anim.tracks = after.tracks;
        m_anim.duration = after.duration;
        m_anim.speed = after.speed;
        if (loopChanged) m_anim.setLoop(after.loop, after.repeat);
        if (changed) changed();
    }

    // ---- the editor
    class View;
    class Row : public pxs::timelineview::TrackRow
    {
    public:
        Row(View *view, int index) : TrackRow(view, index), m_tl(view->tl) {}
        void fill() override
        {
            TrackRow::fill();
            m_set = true;
            const quint64 holder = track().layer;
            m_port->clear();
            for (const auto *p : m_tl->m_dev.endpoints()) {
                if (p->kind == pxs::devices::Kind::Midi) m_port->addItem(tr("MIDI · %1").arg(QString::fromStdString(p->name)), qulonglong(p->id));
                if (p->kind == pxs::devices::Kind::Osc) m_port->addItem(tr("OSC · %1").arg(QString::fromStdString(p->name)), qulonglong(p->id));
            }
            m_port->addItem(tr("DMX"), qulonglong(0));
            if (m_port->findData(qulonglong(holder)) < 0) m_port->addItem(tr("(a port that is gone)"), qulonglong(holder));
            m_port->setCurrentIndex(m_port->findData(qulonglong(holder)));
            const auto kind = kindOf(holder);
            m_pages->setCurrentIndex(kind == pxs::devices::Kind::Midi ? 0 : kind == pxs::devices::Kind::Osc ? 1 : 2);
            timelinepath::Midi m;
            if (timelinepath::parseMidi(track().param, &m)) {
                m_channel->setValue(m.channel);
                m_what->setCurrentIndex(std::max(0, m_what->findData(m.what)));
                m_number->setValue(m.number);
            }
            m_number->setVisible(m_what->currentData().toString() == QLatin1String("cc") || m_what->currentData().toString() == QLatin1String("note"));
            if (kind == pxs::devices::Kind::Osc) {
                m_address->setText(track().param);
                const auto r = m_tl->m_host.range(holder, track().param);
                m_min->setValue(r.first);
                m_max->setValue(r.second);
            }
            int u = 1, c = 1;
            if (timelinepath::parseDmx(track().param, &u, &c)) { m_universe->setValue(u); m_dmxChannel->setValue(c); }
            m_set = false;
        }

    protected:
        void buildHeader(QGridLayout *g) override
        {
            m_port = new QComboBox;
            m_port->setToolTip(tr("The port the track sends to: a MIDI or an OSC port of the Device Manager, or the DMX"));
            g->addWidget(m_port, g->rowCount(), 0, 1, 4);
            m_pages = new QStackedWidget;
            auto *midi = new QWidget;
            auto *mh = new QHBoxLayout(midi);
            mh->setContentsMargins(0, 0, 0, 0);
            m_channel = new QSpinBox;
            m_channel->setRange(1, 16);
            m_channel->setPrefix(tr("Ch "));
            m_what = new QComboBox;
            m_what->addItem(tr("Control change"), QStringLiteral("cc"));
            m_what->addItem(tr("Note"), QStringLiteral("note"));
            m_what->addItem(tr("Pitch bend"), QStringLiteral("bend"));
            m_what->addItem(tr("Pressure"), QStringLiteral("pressure"));
            m_what->addItem(tr("Program"), QStringLiteral("program"));
            m_number = new QSpinBox;
            m_number->setRange(0, 127);
            mh->addWidget(m_channel);
            mh->addWidget(m_what, 1);
            mh->addWidget(m_number);
            auto *osc = new QWidget;
            auto *oh = new QHBoxLayout(osc);
            oh->setContentsMargins(0, 0, 0, 0);
            m_address = new QLineEdit;
            m_address->setPlaceholderText(QStringLiteral("/address"));
            m_min = new QDoubleSpinBox;
            m_max = new QDoubleSpinBox;
            for (auto *s : {m_min, m_max}) { s->setRange(-1e6, 1e6); s->setDecimals(3); }
            m_min->setPrefix(tr("min "));
            m_max->setPrefix(tr("max "));
            oh->addWidget(m_address, 1);
            oh->addWidget(m_min);
            oh->addWidget(m_max);
            auto *dmx = new QWidget;
            auto *dh = new QHBoxLayout(dmx);
            dh->setContentsMargins(0, 0, 0, 0);
            m_universe = new QSpinBox;
            m_universe->setRange(1, 32768);
            m_universe->setPrefix(tr("Universe "));
            m_dmxChannel = new QSpinBox;
            m_dmxChannel->setRange(1, 512);
            m_dmxChannel->setPrefix(tr("Channel "));
            dh->addWidget(m_universe);
            dh->addWidget(m_dmxChannel);
            dh->addStretch(1);
            m_pages->addWidget(midi);
            m_pages->addWidget(osc);
            m_pages->addWidget(dmx);
            g->addWidget(m_pages, g->rowCount(), 0, 1, 4);
            const auto apply = [this] { retarget(); };
            connect(m_port, &QComboBox::activated, this, apply);
            connect(m_what, &QComboBox::activated, this, apply);
            connect(m_channel, &QSpinBox::editingFinished, this, apply);
            connect(m_number, &QSpinBox::editingFinished, this, apply);
            connect(m_address, &QLineEdit::editingFinished, this, apply);
            connect(m_min, &QDoubleSpinBox::editingFinished, this, apply);
            connect(m_max, &QDoubleSpinBox::editingFinished, this, apply);
            connect(m_universe, &QSpinBox::editingFinished, this, apply);
            connect(m_dmxChannel, &QSpinBox::editingFinished, this, apply);
        }

    private:
        pxs::devices::Kind kindOf(quint64 holder) const
        {
            if (!holder) return pxs::devices::Kind::Dmx;
            const auto *p = m_tl->m_dev.endpoint(holder);
            return p ? p->kind : pxs::devices::Kind::Midi;
        }
        void retarget()
        {
            if (m_set) return;
            auto &t = track();
            const quint64 holder = m_port->currentData().toULongLong();
            const auto kind = kindOf(holder);
            const bool portChanged = holder != t.layer;
            QString path;
            if (kind == pxs::devices::Kind::Dmx) path = timelinepath::dmx(m_universe->value(), m_dmxChannel->value());
            else if (kind == pxs::devices::Kind::Osc) path = m_address->text().trimmed().startsWith(QLatin1Char('/')) ? m_address->text().trimmed() : QStringLiteral("/") + m_address->text().trimmed();
            else {
                const QString what = m_what->currentData().toString();
                path = timelinepath::midi(m_channel->value(), what, what == QLatin1String("cc") || what == QLatin1String("note") ? m_number->value() : -1);
            }
            if (path == QLatin1String("/")) path = QStringLiteral("/value");
            if (kind == pxs::devices::Kind::Osc) m_tl->m_host.ranges[{holder, path}] = {std::min(m_min->value(), m_max->value()), std::max(m_min->value(), m_max->value())};
            t.layer = holder;
            t.param = path;
            const bool note = kind == pxs::devices::Kind::Midi && m_what->currentData().toString() == QLatin1String("note");
            const TrackModes modes = m_tl->m_host.trackModes(holder, path);
            if (!modes.interpolate) t.interpolate = false;
            if (!modes.hold) t.hold = false;
            if (portChanged || t.keys.empty()) {
                const auto r = m_tl->m_host.range(holder, path);
                t.center = (r.first + r.second) / 2;
                t.amplitude = (r.second - r.first) / 2;
                if (t.keys.empty() && !t.oscillator) {
                    pxs::core::timeline::Key k;
                    k.v = note ? std::min(100.0, r.second) : t.center;
                    t.keys = {k};
                }
            }
            fill();
            changed();
        }
        Timeline *m_tl;
        bool m_set = false;
        QComboBox *m_port = nullptr, *m_what = nullptr;
        QStackedWidget *m_pages = nullptr;
        QSpinBox *m_channel = nullptr, *m_number = nullptr, *m_universe = nullptr, *m_dmxChannel = nullptr;
        QLineEdit *m_address = nullptr;
        QDoubleSpinBox *m_min = nullptr, *m_max = nullptr;
    };

    class View : public pxs::timelineview::AnimEditor
    {
    public:
        Timeline *tl;
        explicit View(Timeline *t) : AnimEditor(&t->m_host, nullptr, Layout::Side, true), tl(t)
        {
            auto *bottom = new QHBoxLayout;
            auto *add = new QPushButton(tr("+ Track"));
            add->setToolTip(tr("A track for the first port of the Device Manager (MIDI, else OSC, else DMX): its target is chosen on the track"));
            bottom->addWidget(add);
            bottom->addStretch(1);
            mainLayout()->addLayout(bottom);
            connect(add, &QPushButton::clicked, this, [this] {
                AnimTrack t;
                t.layer = 0;
                t.param = timelinepath::dmx(1, 1);
                for (const auto *p : tl->m_dev.endpoints()) {
                    if (p->kind == pxs::devices::Kind::Midi) { t.layer = p->id; t.param = timelinepath::midi(1, QStringLiteral("cc"), 1); break; }
                    if (p->kind == pxs::devices::Kind::Osc && !t.layer) { t.layer = p->id; t.param = QStringLiteral("/value"); }
                }
                const auto r = tl->m_host.range(t.layer, t.param);
                pxs::core::timeline::Key k;
                k.v = t.center = (r.first + r.second) / 2;
                t.amplitude = (r.second - r.first) / 2;
                t.keys = {k};
                m_edit.tracks.push_back(t);
                commit(tr("Add Track"));
                rebuildRows();
                applyView();
            });
        }

    protected:
        bool fetchPlayback(AnimationPlayback *a) const override
        {
            const Animation &m = tl->m_anim;
            a->id = m.id;
            a->name = m.name;
            a->state = m.state;
            a->loop = m.loop;
            a->position = m.position();
            a->duration = m.duration;
            a->clock = m.clock;
            a->played = m.played();
            a->speed = m.speed;
            a->length = m.length();
            a->backwards = m.backwardsAt(m.clock);
            a->tracks = int(m.tracks.size());
            a->pass = m.pass();
            return true;
        }
        bool fetch(Animation *a) const override { *a = tl->m_anim; return true; }
        void store(const Animation &, const Animation &after, const QString &, const QString &) override { tl->store(after); }
        void control(AnimAction action, double time) override { tl->control(action, time); }
        pxs::timelineview::TrackRow *makeRow(int index) override { return new Row(this, index); }
    };
    friend class View;
    friend class Row;

    pxs::devices::Devices &m_dev;
    Host m_host;
    Sink m_sink;
    AnimPlayer m_player;
    Animation m_anim;
    View *m_view = nullptr;
    QLabel *m_problem = nullptr;
    QTimer m_timer;
    QElapsedTimer m_clock;
    QUdpSocket m_socket;
    std::map<QString, std::shared_ptr<pxs::midi::Output>> m_outputs;
    std::map<QString, QHostAddress> m_hosts;
    std::map<std::pair<quint64, QString>, int> m_last;      // the last whole value sent: the same is not sent again
    std::map<std::pair<quint64, QString>, double> m_lastReal;
    std::set<std::pair<int, int>> m_held;                   // the DMX channels the timeline has taken
    int m_beat = 0;
    bool m_ticking = false;
};
