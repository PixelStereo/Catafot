// Synop: the device manager (src/devicemanager), with the pages that are the application's own: the Timeline and the Log. The Log is told
// everything that is sent and heard; what muting a protocol stops of the application's own listening is wired here.
#pragma once
#include "Common.h"
#include "LogPanel.h"
#include <pxs/devicemanager/SideFrame.h>
#include "Messages.h"
#include "MidiMonitor.h"
#include "NdiAtc.h"
#include "OmtAtc.h"
#include "Timelines.h"

#include <pxs/devicemanager/DmxPage.h>
#include <pxs/devicemanager/Manager.h>
#include <pxs/devicemanager/Pages.h>
#include <pxs/devicemanager/RailIcons.h>
#include <pxs/devicemanager/MediaPages.h>

#include <pxs/core/device/routing.h>

#include <QApplication>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMediaDevices>
#include <QSpinBox>
#include <QVBoxLayout>
#include <functional>
#include <memory>
#include <vector>

class SynopWindow : public QWidget
{
public:
    std::function<void()> changed; // what is to be saved

    SynopWindow(pxs::devices::Devices &devices, pxs::dmx::Sender &sender)
        : m_context(devices, QStringLiteral("Synop")), m_timecodes(m_context, {atcOutput<NdiAtc>(QStringLiteral("ATC · NDI")), atcOutput<OmtAtc>(QStringLiteral("ATC · OMT"))})
    {
        devices.setAudioLister([](bool inputs) {
            QStringList names;
            for (const auto &d : inputs ? QMediaDevices::audioInputs() : QMediaDevices::audioOutputs()) names << d.description();
            return names;
        });
        wireLog();
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        m_manager = new pxs::devicemanager::Manager(m_context);
        layout->addWidget(m_manager);
        addPages(sender);
        m_manager->showPage(1);
        qApp->installEventFilter(this);

        connect(&m_context.router, &pxs::devicemanager::Router::muteChanged, this, [this] {
            m_midiIn.setActive(!m_context.router.muted(pxs::devicemanager::Kind::Midi));
        });
        // What comes in on the port an OSC device receives from (MIDI inputs are all in the Log already)
        connect(&devices, &pxs::devices::Devices::received, this, [this](quint64 id, const QString &path, double value) {
            const auto *d = m_context.devices.find(id);
            if (!d || d->kind != pxs::devicemanager::Kind::Osc || m_context.router.muted(pxs::devicemanager::Kind::Osc)) return;
            logEvent(EventLog::OscIn, {pxs::devicemanager::qs(d->name)}, [&] { return QStringLiteral("%1 = %2").arg(path).arg(value); });
        });
        const auto ports = [this] {
            auto byPort = midiSources(pxs::devicemanager::Direction::In);
            // What is sent on a virtual port comes back as an input of this machine: named for the device it was sent for
            m_midiOut = midiSources(pxs::devicemanager::Direction::Out); // kept: asking for the ports at each message is slow
            const auto &out = m_midiOut;
            for (auto i = out.constBegin(); i != out.constEnd(); ++i)
                if (!byPort.contains(i.key())) byPort.insert(i.key(), i.value());
            m_midiIn.setDevices(byPort);
        };
        connect(&devices, &pxs::devices::Devices::changed, this, ports);
        ports();
        const auto save = [this] { if (changed) changed(); };
        connect(&devices, &pxs::devices::Devices::changed, this, save);
        connect(&m_context.history, &pxs::devicemanager::History::changed, this, save);
        connect(&m_timecodes, &pxs::devicemanager::Timecodes::changed, this, save);
    }

    // The pages go first: they use what is held here, which would be gone before the children of a widget are
    ~SynopWindow() override { delete m_manager; }

    pxs::devicemanager::Context &context() { return m_context; }
    pxs::devicemanager::Manager &manager() { return *m_manager; }
    pxs::devicemanager::Timecodes &timecodes() { return m_timecodes; }
    pxs::devicemanager::DmxPage &dmx() { return *m_dmx; }
    Timelines &timelines() { return *m_timelines; }
    Timeline &timeline() { return *m_timelines->current(); } // the one selected

    QJsonObject toJson() const
    {
        QJsonArray outputs;
        for (const auto &o : m_dmx->outputs()) outputs.append(o.toJson());
        QJsonArray inputs;
        for (const auto &i : m_dmx->inputs()) inputs.append(i.toJson());
        return QJsonObject{{"registry", m_context.devices.toJson()}, {"dmx_outputs", outputs}, {"dmx_inputs", inputs}, {"timecodes", m_timecodes.toJson()},
                           {"timelines", m_timelines->toJson()}};
    }
    // What was kept: no step to undo
    void fromJson(const QJsonObject &o)
    {
        if (o.isEmpty()) return;
        QList<pxs::dmx::Output> outputs;
        for (const auto &v : o.value("dmx_outputs").toArray()) outputs.append(pxs::dmx::Output::fromJson(v.toObject()));
        m_dmx->setOutputs(outputs);
        const QJsonArray ins = o.value("dmx_inputs").toArray();
        m_dmx->setInputs({pxs::devicemanager::DmxInput::fromJson(ins.at(0).toObject(), false), pxs::devicemanager::DmxInput::fromJson(ins.at(1).toObject(), true)});
        m_timecodes.fromJson(o.value("timecodes").toObject()); // before the devices: a clock made finds its settings
        m_context.devices.fromJson(o.value("registry").toObject());
        m_timelines->fromJson(o);
        m_timelineKnown = m_timelines->toJson();
        m_manager->updateRail();
    }

protected:
    // The keys, as they reach a window: once, however many widgets they then go through
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if ((e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease) && o->isWindowType()) {
            const auto *k = static_cast<QKeyEvent *>(e);
            if (!(k->key() == Qt::Key_unknown && k->text().isEmpty()))
                logEvent(EventLog::Keyboard, [&] {
                    const QString name = QKeySequence(k->key() | int(k->modifiers() & ~Qt::KeypadModifier)).toString(QKeySequence::NativeText);
                    return QStringLiteral("%1 = %2%3").arg(name.isEmpty() ? QStringLiteral("0x%1").arg(k->key(), 0, 16) : name)
                        .arg(e->type() == QEvent::KeyPress ? 1 : 0).arg(k->isAutoRepeat() ? QStringLiteral(" (auto-repeat)") : QString());
                });
        }
        return QWidget::eventFilter(o, e);
    }

private:
    template <typename Atc>
    static pxs::devicemanager::TimecodeExtra atcOutput(const QString &label)
    {
        struct Output : pxs::devicemanager::TimecodeOutput {
            Output(const QString &name, std::function<TcReading()> read) : atc(name, std::move(read)) {}
            QString status() const override { return atc.status(); }
            Atc atc;
        };
        return {label, [](const QString &name, std::function<TcReading()> read) {
                    return std::unique_ptr<pxs::devicemanager::TimecodeOutput>(new Output(name, std::move(read)));
                }};
    }

    // The names of the MIDI devices patched on each port, one way
    QHash<QString, QStringList> midiSources(pxs::devicemanager::Direction direction) const
    {
        QHash<QString, QStringList> byPort;
        for (const auto *d : m_context.devices.all()) {
            if (d->kind != pxs::devicemanager::Kind::Midi) continue;
            for (const auto &p : d->patches) {
                const auto *e = p.direction == direction ? m_context.devices.endpoint(p.endpoint) : nullptr;
                if (!e) continue;
                QString port = pxs::devicemanager::qs(e->isVirtual() ? pxs::core::device::virtualPortName(*e, direction) : e->midiPort);
                if (port.isEmpty()) // the first port of the machine
                    port = (direction == pxs::devicemanager::Direction::In ? pxs::midi::inputNames() : pxs::midi::outputNames()).value(0);
                QStringList &names = byPort[port];
                if (!names.contains(pxs::devicemanager::qs(d->name))) names << pxs::devicemanager::qs(d->name);
            }
        }
        return byPort;
    }
    // The devices of a kind one of whose ports is as asked
    template <typename Match>
    QStringList devicesOn(pxs::devicemanager::Kind kind, pxs::devicemanager::Direction direction, Match match) const
    {
        QStringList names;
        for (const auto *d : m_context.devices.all()) {
            if (d->kind != kind) continue;
            for (const auto &p : d->patches) {
                const auto *e = p.direction == direction ? m_context.devices.endpoint(p.endpoint) : nullptr;
                if (e && match(*e)) {
                    names << pxs::devicemanager::qs(d->name);
                    break;
                }
            }
        }
        return names;
    }
    // The devices a channel of the Log can be filtered by
    QStringList logDevices(int channel) const
    {
        using pxs::devicemanager::Kind;
        QStringList names;
        for (const auto *d : m_context.devices.all()) {
            const bool of = channel == EventLog::OscIn ? d->kind == Kind::Osc || d->kind == Kind::OscQuery
                          : channel == EventLog::MidiIn ? d->kind == Kind::Midi
                          : channel == EventLog::TimecodeIn && d->kind == Kind::Timecode;
            if (of) names << pxs::devicemanager::qs(d->name);
        }
        return names;
    }

    void wireLog()
    {
        using pxs::devicemanager::Direction;
        using pxs::devicemanager::Kind;
        using pxs::devicemanager::qs;
        const auto json = [](const QJsonArray &v) { return QString::fromUtf8(QJsonDocument(v).toJson(QJsonDocument::Compact)); };
        m_context.router.sentOsc = [this](const pxs::devicemanager::Endpoint &to, const QString &path, double value) {
            if (!EventLog::instance().wants(EventLog::OscOut)) return;
            const auto who = devicesOn(Kind::Osc, Direction::Out, [&](const auto &e) { return e.host == to.host && e.port == to.port; });
            logEvent(EventLog::OscOut, who, [&] { return QStringLiteral("%1:%2 %3 = %4").arg(qs(to.host)).arg(to.port).arg(path).arg(value); });
        };
        m_context.router.sentMidi = [this](const QString &port, const std::vector<uint8_t> &m) {
            if (!EventLog::instance().wants(EventLog::MidiOut)) return;
            logEvent(EventLog::MidiOut, m_midiOut.value(port), [&] { return port + QStringLiteral(" · ") + midiText(m.data(), m.size()); });
        };
        // An OSCQuery server is named by what its view calls it: a device's name, or its address
        const auto server = [this](const QString &label) {
            for (const auto *d : m_context.devices.all()) {
                if (d->kind != Kind::OscQuery) continue;
                for (const auto &p : d->patches) {
                    const auto *e = m_context.devices.endpoint(p.endpoint);
                    if (qs(d->name) == label || (e && pxs::devicemanager::ports::label(*e) == label)) return QStringList{qs(d->name)};
                }
            }
            return QStringList();
        };
        m_context.remoteWrote = [json, server](const QString &from, const QString &path, const QJsonArray &v) {
            const QStringList who = server(from);
            logEvent(EventLog::OscOut, who, [&] { return who.contains(from) ? QStringLiteral("%1 = %2").arg(path, json(v)) : QStringLiteral("%1 %2 = %3").arg(from, path, json(v)); });
        };
        m_context.remoteReceived = [json, server](const QString &from, const QString &path, const QJsonArray &v) {
            const QStringList who = server(from);
            logEvent(EventLog::OscIn, who, [&] { return who.contains(from) ? QStringLiteral("%1 = %2").arg(path, json(v)) : QStringLiteral("%1 %2 = %3").arg(from, path, json(v)); });
        };
        m_timecodes.heard = [this](const QString &protocol, const QString &from, const Timecode &tc) {
            if (!EventLog::instance().wants(EventLog::TimecodeIn)) return;
            const auto who = devicesOn(Kind::Timecode, Direction::In, [&](const auto &e) {
                return from == pxs::devicemanager::ports::label(e) || from == qs(e.midiPort) || from == qs(e.audioDevice)
                    || (e.isVirtual() && from == qs(pxs::core::device::virtualPortName(e, Direction::In)));
            });
            logEvent(EventLog::TimecodeIn, who, [&] { return QStringLiteral("%1 · %2 · %3").arg(protocol, from, tc.toString()); });
        };
    }

    void addPages(pxs::dmx::Sender &sender)
    {
        using pxs::devicemanager::Kind;
        namespace icons = pxs::devicemanager::railicons;
        auto &devices = m_context.devices;
        const auto count = [&devices](Kind kind) {
            return [&devices, kind] {
                int n = 0;
                for (const auto *d : devices.all()) n += d->kind == kind;
                return n;
            };
        };
        const auto online = [&devices](Kind kind) {
            return [&devices, kind] {
                for (const auto *d : devices.all()) {
                    if (d->kind != kind) continue;
                    if (devices.online(d->id)) return true; // which looks at the first output only
                    for (const auto &p : d->patches)
                        if (devices.patchOnline(p)) return true;
                }
                return false;
            };
        };
        m_manager->addPage({tr("OSC"), tr("Receivers to send messages to"), icons::osc, new pxs::devicemanager::OscPage(m_context), Kind::Osc,
                            tr("Nothing is sent to an OSC device."), count(Kind::Osc), online(Kind::Osc)});
        m_manager->addPage({tr("OSCQuery"), tr("Servers found on the network, their values and controls"), icons::oscquery, new pxs::devicemanager::OscQueryPage(m_context),
                            Kind::OscQuery, tr("The trees of the servers are not shown, and nothing is written to them."), count(Kind::OscQuery), online(Kind::OscQuery)});
        m_manager->addPage({tr("MIDI"), tr("Devices, the ports they are on, and what comes in"), icons::midi, new pxs::devicemanager::MidiPage(m_context), Kind::Midi,
                            tr("Nothing is sent to MIDI (MTC included), and no input is heard. The ports stay declared."), count(Kind::Midi), online(Kind::Midi)});
        m_dmx = new pxs::devicemanager::DmxPage(m_context, sender);
        m_dmx->heard = [](const QString &line) { logEvent(EventLog::DmxIn, [&] { return line; }); };
        m_manager->addPage({tr("DMX"), tr("Art-Net and sACN outputs, and the network monitor"), icons::dmx, m_dmx, Kind::Dmx,
                            tr("No DMX is sent (the outputs stop, as when they are switched off) and the network is not heard."),
                            [this] { return int(m_dmx->outputs().size()); },
                            [this] {
                                for (const auto &o : m_dmx->outputs())
                                    if (o.enabled) return true;
                                return false;
                            }});
        m_manager->addPage({tr("Timecode"), tr("Clocks, read from MIDI or audio and sent as MTC, LTC and ATC"), icons::timecode,
                            new pxs::devicemanager::TimecodePage(m_context, m_timecodes), Kind::Timecode,
                            tr("No timecode is read or sent (MTC, LTC and NDI stop). The clocks and their settings are kept."), count(Kind::Timecode),
                            [this] {
                                for (const auto *d : m_context.devices.all())
                                    if (d->kind == Kind::Timecode && m_timecodes.online(d->id)) return true;
                                return false;
                            }});
        m_manager->addPage({tr("Audio"), tr("The audio devices of the machine and their level"), icons::audio, new pxs::devicemanager::AudioPage(m_context), Kind::Audio,
                            tr("No input is listened to, no test signal is played, and no LTC is read or sent."),
                            [&devices] {
                                int n = 0;
                                for (const auto *e : devices.endpoints()) n += e->kind == Kind::Audio;
                                return n;
                            },
                            [&devices] {
                                for (const auto *e : devices.endpoints())
                                    if (e->kind == Kind::Audio && devices.endpointOnline(e->id)) return true;
                                return false;
                            }});
        m_manager->addPage({tr("Timeline"), tr("MIDI, OSC and DMX over time: keys or a wave on each track"), icons::timeline, timelinePage(), std::nullopt,
                            QString(), [this] { return m_timelines->count(); }, {}});
        m_manager->addPage({tr("Log"), tr("Everything that is sent and heard"), icons::log, logPage(), std::nullopt, QString(), {}, {}});
    }

    QWidget *timelinePage()
    {
        m_timelines = new Timelines(m_context);
        m_timelineKnown = m_timelines->toJson();
        // The DMX channels of the tracks are a layer over the grid's own, all sent once a step
        m_timelines->dmx = [this](int u, int channel, int value) { m_dmx->play(u, channel, value); };
        m_timelines->dmxRelease = [this](int u, int channel) { m_dmx->release(u, channel); };
        m_timelines->dmxDone = [this] { m_dmx->flush(); };
        m_timelines->changed = [this] {
            const QJsonArray after = m_timelines->toJson();
            if (!m_context.history.restoring() && after != m_timelineKnown) {
                const auto put = [this](const QJsonArray &saved) {
                    m_timelines->setAll(saved);
                    m_timelineKnown = m_timelines->toJson();
                };
                m_context.history.step(tr("Edit Timelines"), [put, before = m_timelineKnown] { put(before); }, [put, after] { put(after); });
            }
            m_timelineKnown = after;
            if (changed) changed();
        };
        return m_timelines;
    }

    QWidget *logPage()
    {
        auto *page = new QWidget;
        auto *log = new LogPanel;
        log->devices = [this](int channel) { return logDevices(channel); };
        auto *column = pxs::devicemanager::sideFrame(page, log);
        column->addWidget(log->side());
        column->addStretch(1);
        return page;
    }
    pxs::devicemanager::Context m_context;
    pxs::devicemanager::Timecodes m_timecodes;
    MidiMonitor m_midiIn;
    QHash<QString, QStringList> m_midiOut; // the devices that send to each port
    pxs::devicemanager::Manager *m_manager = nullptr;
    pxs::devicemanager::DmxPage *m_dmx = nullptr;
    Timelines *m_timelines = nullptr;
    QJsonArray m_timelineKnown;
};
