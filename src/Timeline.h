// The timeline of pxs-qt (its editor: keys or a wave on each track, its transport) driving what a track is aimed at:
//  - a MIDI device: a channel, and a control change, the pitch bend, the pressure, a program change, or a note (flags only);
//  - an OSC device: an address, over the range typed (a float);
//  - the DMX: a channel of a universe (0 to 255), taken as the grid does (the channel is ours until it is let go).
// A track says which in two words, as the timelines of pxs-qt do: its holder (the device, 0 for the DMX) and its path: "ch3/cc/74",
// "ch1/bend", "ch1/pressure", "ch1/program", "ch1/note/60", "/an/address", "dmx/1/12". What is sent goes to every output of the device,
// through the router of the device manager. The name and the kind of each device aimed at are kept with the tracks: one that is gone is
// still named, and its tracks are given to another one in one go.
#pragma once
#include <pxs/devicemanager/Absent.h>
#include <pxs/devicemanager/Context.h>
#include "Messages.h"

#include <AnimPlayer.h>
#include <pxs/TimelineEditor.h>
#include <pxs/TimelineHost.h>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QPointer>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <map>
#include <set>
#include <optional>
#include <functional>
#include <vector>
#include <algorithm>
#include <cmath>
#include <array>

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
    std::function<void()> changed; // what is to be saved
    // The DMX: a channel is set (the grid's levels, the channel is ours), then once a step it is all sent; or a channel is let go
    std::function<void(int universe, int channel, int value)> dmx;
    std::function<void()> dmxDone;
    std::function<void(int universe, int channel)> dmxRelease;

    explicit Timeline(pxs::devicemanager::Context &context) : m_context(context), m_dev(context.devices), m_host(this), m_sink(this)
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
        m_view->setFiltersInRows(true); // each track's filters under its lane: the editor of pxs-qt, as it is
        m_lost = new QWidget;
        m_lost->setObjectName(QStringLiteral("relinkBar"));
        auto *lost = new QHBoxLayout(m_lost);
        lost->setContentsMargins(8, 0, 8, 0);
        m_lostText = new QLabel;
        m_lostText->setWordWrap(true);
        m_lostTo = new QComboBox;
        m_lostTo->setObjectName(QStringLiteral("relinkTo"));
        auto *relinkButton = new QPushButton(tr("Relink"));
        relinkButton->setObjectName(QStringLiteral("relink"));
        lost->addWidget(m_lostText, 1);
        lost->addWidget(m_lostTo);
        lost->addWidget(relinkButton);
        connect(relinkButton, &QPushButton::clicked, this, [this] {
            if (m_lostTo->currentIndex() >= 0) relink(m_lostHolder, m_lostTo->currentData().toULongLong());
        });
        m_lost->hide();
        v->addWidget(m_lost);
        v->addWidget(m_problem);
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(10);
        connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
        m_clock.start();
        m_uptime.start();
        m_timer.start();
        connect(&m_dev, &pxs::devices::Devices::changed, this, [this] { redraw(); });
    }

    QJsonObject toJson() const
    {
        QJsonArray ranges;
        for (const auto &[key, r] : m_host.ranges)
            if (usedBy(key.first, key.second))
                ranges.append(QJsonObject{{"holder", double(key.first)}, {"path", key.second}, {"min", r.first}, {"max", r.second}});
        QJsonArray targets;
        std::set<quint64> listed;
        for (const auto &t : m_anim.tracks) {
            const auto target = targetOf(t.layer);
            if (t.layer && target && listed.insert(t.layer).second)
                targets.append(QJsonObject{{"holder", double(t.layer)}, {"kind", int(target->first)}, {"name", target->second}});
        }
        return QJsonObject{{"timeline", animationDefinitionToJson(m_anim)}, {"ranges", ranges}, {"targets", targets}};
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
        m_targets.clear(); // another project's names never answer for this one's devices
        for (const auto &v : o.value("targets").toArray()) {
            const QJsonObject target = v.toObject();
            m_targets[quint64(target.value("holder").toDouble())] = {pxs::devices::Kind(target.value("kind").toInt()), target.value("name").toString()};
        }
        redraw();
    }
    // The tracks aimed at one device are given to another of its kind
    void relink(quint64 from, quint64 to)
    {
        const auto was = targetOf(from);
        const auto *d = m_dev.find(to);
        if (!from || !d || (was && was->first != d->kind)) return;
        for (auto &t : m_anim.tracks) {
            if (t.layer != from) continue;
            if (const auto range = m_host.ranges.find({from, t.param}); range != m_host.ranges.end()) m_host.ranges[{to, t.param}] = range->second;
            t.layer = to;
        }
        m_last.clear();
        m_lastReal.clear();
        m_failed.clear();
        remember();
        showLost();
        m_view->reload();
        if (changed) changed();
    }
    void transport(AnimAction action, double time = 0) { control(action, time); } // the buttons of the editor do the same
    int trackCount() const { return int(m_anim.tracks.size()); }
    QString name() const { return m_anim.name; }
    void setName(const QString &name)
    {
        if (name == m_anim.name) return;
        m_anim.name = name;
        m_view->reload();
        if (changed) changed();
    }
    void stop() { stopAll(); } // it plays no more, and what it holds of the DMX is let go
    const Animation &animation() const { return m_anim; }

private:
    // ---- the devices aimed at, whether they are there or not
    // The editor keeps its rows when the tracks are the same: what they say of the devices is written again, but only when a name or a
    // device changed, since the devices also tell of what happens on the network while an address is being typed
    void redraw()
    {
        remember();
        showLost();
        m_view->reload();
        QString named;
        for (const auto *d : m_dev.all()) named += QStringLiteral("%1/%2/%3;").arg(d->id).arg(int(d->kind)).arg(QString::fromStdString(d->name));
        for (const auto &[holder, target] : m_targets) named += QStringLiteral("%1=%2;").arg(holder).arg(target.second);
        if (named == m_named) return;
        m_named = named;
        m_view->refill();
    }
    std::optional<std::pair<pxs::devices::Kind, QString>> targetOf(quint64 holder) const
    {
        if (const auto *d = m_dev.find(holder)) return std::make_pair(d->kind, QString::fromStdString(d->name));
        if (const auto it = m_targets.find(holder); it != m_targets.end()) return it->second;
        return std::nullopt;
    }
    void remember()
    {
        for (const auto &t : m_anim.tracks)
            if (const auto *d = m_dev.find(t.layer)) m_targets[t.layer] = {d->kind, QString::fromStdString(d->name)};
    }
    static QString targetText(const std::pair<pxs::devices::Kind, QString> &target)
    {
        return (target.first == pxs::devices::Kind::Osc ? tr("OSC · %1") : tr("MIDI · %1")).arg(target.second);
    }
    // The bar under the tracks: the first device that is gone, how many tracks aim at it, and what could take them
    void showLost()
    {
        m_lostHolder = 0;
        for (const auto &t : m_anim.tracks)
            if (t.layer && !m_dev.find(t.layer)) { m_lostHolder = t.layer; break; }
        m_lost->setVisible(m_lostHolder != 0);
        if (!m_lostHolder) return;
        int tracks = 0;
        for (const auto &t : m_anim.tracks) tracks += t.layer == m_lostHolder;
        const auto target = targetOf(m_lostHolder);
        m_lostText->setText(tr("%n track(s) aim at %1, which is gone.", nullptr, tracks).arg(target ? targetText(*target) : tr("a device")));
        const quint64 chosen = m_lostTo->currentData().toULongLong();
        m_lostTo->clear();
        for (const auto *d : m_dev.all())
            if ((d->kind == pxs::devices::Kind::Osc || d->kind == pxs::devices::Kind::Midi) && (!target || d->kind == target->first))
                m_lostTo->addItem(targetText({d->kind, QString::fromStdString(d->name)}), qulonglong(d->id));
        m_lostTo->setCurrentIndex(std::max(0, m_lostTo->findData(qulonglong(chosen))));
        const bool any = m_lostTo->count() > 0;
        m_lostTo->setVisible(any);
        m_lost->findChild<QPushButton *>()->setEnabled(any);
        if (!any) m_lostText->setText(m_lostText->text() + QLatin1Char(' ') + tr("Add a device of that kind to relink them."));
    }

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

    // One value to its target; false when nothing was sent. `event`: a flag (a note is on, then off 100 ms later) and not a value of a lane
    bool put(quint64 holder, const QString &path, double value, bool event)
    {
        const auto problem = [this](const QString &why) { m_problem->setText(why); return false; };
        const auto target = std::make_pair(holder, path);
        // A partial send (one output of several) is said, and counts as sent
        const auto sent = [this, target](const pxs::devicemanager::Router::Result &r) {
            m_problem->setText(r.problem);
            if (r.sent > 0) m_failed.erase(target);
            else m_failed[target] = m_uptime.elapsed();
            return r.sent > 0;
        };
        // A target that took nothing is left alone for a moment: opening a port that is not there, a hundred times a second, stalls the window
        if (const auto failed = m_failed.find(target); !event && failed != m_failed.end() && m_uptime.elapsed() - failed->second < 500)
            return false;
        int universe = 0, channel = 0;
        if (!holder) {
            if (!timelinepath::parseDmx(path, &universe, &channel)) return problem(tr("%1: not a DMX channel").arg(path));
            if (m_context.router.muted(pxs::devicemanager::Kind::Dmx)) return problem(tr("DMX is muted"));
            const int level = std::clamp(int(std::lround(value)), 0, 255);
            if (!event && m_last.count({holder, path}) && m_last[{holder, path}] == level) return false;
            m_last[{holder, path}] = level;
            if (dmx) dmx(universe, channel, level);
            m_held.insert({universe, channel});
            return true;
        }
        const auto *d = m_dev.find(holder);
        if (!d) {
            const auto target = targetOf(holder);
            return problem(tr("%1: %2 is gone").arg(path, target ? targetText(*target) : tr("its device")));
        }
        if (d->kind == pxs::devicemanager::Kind::Osc) {
            if (!event && m_lastReal.count({holder, path}) && m_lastReal[{holder, path}] == value) return false;
            if (!sent(m_context.router.sendOsc(holder, path, value))) return false;
            m_lastReal[{holder, path}] = value; // only what left: a host found later gets the value
            return true;
        }
        timelinepath::Midi m;
        if (!timelinepath::parseMidi(path, &m)) return problem(tr("%1: not a MIDI target").arg(path));
        const bool note = m.what == QLatin1String("note");
        if (!event && note) return problem(tr("%1: a note is sent by flags, uncheck Interpolate and Hold").arg(path));
        const int level = std::lround(value);
        if (!event && m_last.count({holder, path}) && m_last[{holder, path}] == level) return false;
        const QString line = m.what == QLatin1String("cc") ? QStringLiteral("cc %1").arg(m.number)
            : m.what == QLatin1String("program") ? QStringLiteral("pc")
            : note ? QStringLiteral("note %1").arg(m.number)
            : m.what; // bend, pressure
        if (!sent(sendMidi(holder, line, m.channel, note && value <= 0 ? 100 : value))) return false;
        m_last[{holder, path}] = level;
        if (note)
            QTimer::singleShot(100, this, [this, holder, m] { // released: a flag has no length
                sendMidi(holder, QStringLiteral("off %1").arg(m.number), m.channel, 0);
            });
        return true;
    }
    pxs::devicemanager::Router::Result sendMidi(quint64 device, const QString &line, int channel, double value)
    {
        QString error;
        const auto messages = midiMessages(line, {channel}, value, &error);
        if (messages.empty()) return {0, error};
        return m_context.router.sendMidi(device, messages);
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
        if (action == AnimAction::Play || action == AnimAction::Rewind || action == AnimAction::Stop) { m_last.clear(); m_lastReal.clear(); m_failed.clear(); }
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
        remember();
        showLost();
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
            for (const auto *d : m_tl->m_dev.all()) {
                if (d->kind == pxs::devices::Kind::Midi) m_port->addItem(tr("MIDI · %1").arg(QString::fromStdString(d->name)), qulonglong(d->id));
                if (d->kind == pxs::devices::Kind::Osc) m_port->addItem(tr("OSC · %1").arg(QString::fromStdString(d->name)), qulonglong(d->id));
            }
            m_port->addItem(tr("DMX"), qulonglong(0));
            if (m_port->findData(qulonglong(holder)) < 0) {
                const auto target = m_tl->targetOf(holder);
                m_port->addItem(target ? tr("%1 (gone)").arg(targetText(*target)) : tr("(a device that is gone)"), qulonglong(holder));
                pxs::devicemanager::absent::mark(m_port, m_port->count() - 1);
            }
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
            m_port->setToolTip(tr("What the track sends to: a MIDI or an OSC device of the Device Manager, or the DMX"));
            pxs::devicemanager::absent::follow(m_port);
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
            auto *osc = new QWidget; // the address on a line of its own: where the track points is read whole
            auto *oh = new QGridLayout(osc);
            oh->setContentsMargins(0, 0, 0, 0);
            m_address = new QLineEdit;
            m_address->setPlaceholderText(QStringLiteral("/address"));
            m_min = new QDoubleSpinBox;
            m_max = new QDoubleSpinBox;
            for (auto *s : {m_min, m_max}) { s->setRange(-1e6, 1e6); s->setDecimals(3); }
            m_min->setPrefix(tr("min "));
            m_max->setPrefix(tr("max "));
            oh->addWidget(m_address, 0, 0, 1, 2);
            oh->addWidget(m_min, 1, 0);
            oh->addWidget(m_max, 1, 1);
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
            const auto target = m_tl->targetOf(holder);
            return target ? target->first : pxs::devices::Kind::Midi;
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
        std::vector<QPointer<Row>> rows; // one for each track, in their order
        void refill()
        {
            for (size_t i = 0; i < std::min(rows.size(), tl->m_anim.tracks.size()); ++i)
                if (rows[i]) rows[i]->fill();
        }
        explicit View(Timeline *t) : AnimEditor(&t->m_host, nullptr, Layout::Side, true), tl(t)
        {
            auto *bottom = new QHBoxLayout;
            auto *add = new QPushButton(tr("+ Track"));
            add->setToolTip(tr("A track for the first device (MIDI, else OSC, else DMX): its target is chosen on the track"));
            bottom->addWidget(add);
            bottom->addStretch(1);
            mainLayout()->addLayout(bottom);
            connect(add, &QPushButton::clicked, this, [this] {
                AnimTrack t;
                t.layer = 0;
                t.param = timelinepath::dmx(1, 1);
                for (const auto *p : tl->m_dev.all()) {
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
        pxs::timelineview::TrackRow *makeRow(int index) override
        {
            if (index == 0) rows.clear();
            auto *row = new Row(this, index);
            rows.push_back(row);
            return row;
        }
    };
    friend class View;
    friend class Row;

    pxs::devicemanager::Context &m_context;
    pxs::devices::Devices &m_dev;
    Host m_host;
    Sink m_sink;
    AnimPlayer m_player;
    Animation m_anim;
    View *m_view = nullptr;
    QLabel *m_problem = nullptr;
    QTimer m_timer;
    QElapsedTimer m_clock, m_uptime;
    std::map<std::pair<quint64, QString>, qint64> m_failed;  // when a target last took nothing
    std::map<quint64, std::pair<pxs::devices::Kind, QString>> m_targets; // what each device aimed at was last: its kind and its name
    QWidget *m_lost = nullptr;
    QLabel *m_lostText = nullptr;
    QComboBox *m_lostTo = nullptr;
    quint64 m_lostHolder = 0;
    QString m_named; // the devices as the rows last wrote them
    std::map<std::pair<quint64, QString>, int> m_last;      // the last whole value sent: the same is not sent again
    std::map<std::pair<quint64, QString>, double> m_lastReal;
    std::set<std::pair<int, int>> m_held;                   // the DMX channels the timeline has taken
    int m_beat = 0;
    bool m_ticking = false;
};
