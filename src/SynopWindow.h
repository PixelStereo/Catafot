// Synop: the device manager (src/devicemanager), with the pages that are the application's own: the Timeline and the Log. The Log is told
// everything that is sent and heard; what muting a protocol stops of the application's own listening is wired here.
#pragma once
#include "Common.h"
#include "LogPanel.h"
#include <pxs/devicemanager/SideFrame.h>
#include "Messages.h"
#include "MidiMonitor.h"
#include "NdiAtc.h"
#include "OscListener.h"
#include "Timelines.h"

#include <pxs/devicemanager/DmxPage.h>
#include <pxs/devicemanager/Manager.h>
#include <pxs/devicemanager/Pages.h>
#include <pxs/devicemanager/RailIcons.h>
#include <pxs/devicemanager/MediaPages.h>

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
        : m_context(devices, QStringLiteral("Synop")), m_timecodes(m_context, ndiOutput())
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
            m_oscIn.setActive(!m_context.router.muted(pxs::devicemanager::Kind::Osc));
        });
        // What comes in on the port an OSC device receives from (MIDI inputs are all in the Log already)
        connect(&devices, &pxs::devices::Devices::received, this, [this](quint64 id, const QString &path, double value) {
            const auto *d = m_context.devices.find(id);
            if (!d || d->kind != pxs::devicemanager::Kind::Osc || m_context.router.muted(pxs::devicemanager::Kind::Osc)) return;
            logEvent(EventLog::OscIn, [&] { return QStringLiteral("%1 %2 = %3").arg(pxs::devicemanager::qs(d->name), path).arg(value); });
        });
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
    OscListener &oscInput() { return m_oscIn; }

    QJsonObject toJson() const
    {
        QJsonArray outputs;
        for (const auto &o : m_dmx->outputs()) outputs.append(o.toJson());
        QJsonArray inputs;
        for (const auto &i : m_dmx->inputs()) inputs.append(i.toJson());
        return QJsonObject{{"registry", m_context.devices.toJson()}, {"dmx_outputs", outputs}, {"dmx_inputs", inputs}, {"timecodes", m_timecodes.toJson()},
                           {"timelines", m_timelines->toJson()},
                           {"osc_input", QJsonObject{{"on", m_oscIn.enabled()}, {"port", m_oscPort->value()}}}};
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
        const QJsonObject in = o.value("osc_input").toObject();
        m_oscPort->setValue(in.value("port").toInt(8000));
        if (in.value("on").toBool()) m_oscIn.enable(quint16(m_oscPort->value()));
        else m_oscIn.stop();
        refreshOscInput();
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
    static pxs::devicemanager::TimecodeExtra ndiOutput()
    {
        struct Output : pxs::devicemanager::TimecodeOutput {
            Output(const QString &name, NdiAtc::Reading read) : atc(name, std::move(read)) {}
            QString status() const override { return atc.status(); }
            NdiAtc atc;
        };
        return {QStringLiteral("ATC · NDI"), [](const QString &name, std::function<TcReading()> read) {
                    return std::unique_ptr<pxs::devicemanager::TimecodeOutput>(new Output(name, std::move(read)));
                }};
    }

    void wireLog()
    {
        const auto json = [](const QJsonArray &v) { return QString::fromUtf8(QJsonDocument(v).toJson(QJsonDocument::Compact)); };
        m_context.router.sentOsc = [](const pxs::devicemanager::Endpoint &to, const QString &path, double value) {
            logEvent(EventLog::OscOut, [&] { return QStringLiteral("%1:%2 %3 = %4").arg(pxs::devicemanager::qs(to.host)).arg(to.port).arg(path).arg(value); });
        };
        m_context.router.sentMidi = [](const QString &port, const std::vector<uint8_t> &m) {
            logEvent(EventLog::MidiOut, [&] { return port + QStringLiteral(" · ") + midiText(m.data(), m.size()); });
        };
        m_context.remoteWrote = [json](const QString &server, const QString &path, const QJsonArray &v) {
            logEvent(EventLog::OscOut, [&] { return QStringLiteral("%1 %2 = %3").arg(server, path, json(v)); });
        };
        m_context.remoteReceived = [json](const QString &server, const QString &path, const QJsonArray &v) {
            logEvent(EventLog::OscIn, [&] { return QStringLiteral("%1 %2 = %3").arg(server, path, json(v)); });
        };
        m_timecodes.heard = [](const QString &protocol, const QString &from, const Timecode &tc) {
            logEvent(EventLog::TimecodeIn, [&] { return QStringLiteral("%1 · %2 · %3").arg(protocol, from, tc.toString()); });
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
                            tr("Nothing is sent to an OSC device, and the Log does not listen."), count(Kind::Osc), online(Kind::Osc)});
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
        auto *column = pxs::devicemanager::sideFrame(page, log);
        column->addWidget(log->side());
        column->addSpacing(14);
        m_oscOn = new QCheckBox(tr("Listen to OSC on UDP port"));
        m_oscOn->setToolTip(tr("Every OSC message that arrives on this port is a line of the Log (OSC IN): its sender, its address and its typed arguments"));
        m_oscPort = new QSpinBox;
        m_oscPort->setRange(0, 65535);
        m_oscPort->setValue(8000);
        m_oscPort->setToolTip(tr("0: any free port"));
        m_oscStatus = new QLabel;
        m_oscStatus->setWordWrap(true);
        column->addWidget(m_oscOn);
        column->addWidget(m_oscPort);
        column->addWidget(m_oscStatus);
        column->addStretch(1);
        const auto apply = [this] {
            if (m_oscOn->isChecked()) m_oscIn.enable(quint16(m_oscPort->value()));
            else m_oscIn.stop();
            refreshOscInput();
            if (changed) changed();
        };
        connect(m_oscOn, &QCheckBox::toggled, this, apply);
        connect(m_oscPort, &QSpinBox::editingFinished, this, [this, apply] { if (m_oscOn->isChecked()) apply(); });
        m_oscIn.changed = [this] { refreshOscInput(); };
        refreshOscInput();
        return page;
    }
    void refreshOscInput()
    {
        const QSignalBlocker block(m_oscOn);
        m_oscOn->setChecked(m_oscIn.enabled());
        QString text;
        if (!m_oscIn.enabled()) text = tr("Not listening");
        else if (m_context.router.muted(pxs::devicemanager::Kind::Osc)) text = tr("OSC is muted");
        else if (!m_oscIn.error().isEmpty()) text = tr("Cannot listen: %1").arg(m_oscIn.error());
        else text = tr("Listening on port %1 · %2 messages").arg(m_oscIn.port()).arg(m_oscIn.received());
        m_oscStatus->setText(text);
        if (m_oscIn.listening() && m_oscPort->value() == 0) {
            const QSignalBlocker b(m_oscPort);
            m_oscPort->setValue(m_oscIn.port());
        }
    }

    pxs::devicemanager::Context m_context;
    pxs::devicemanager::Timecodes m_timecodes;
    OscListener m_oscIn;
    MidiMonitor m_midiIn;
    pxs::devicemanager::Manager *m_manager = nullptr;
    pxs::devicemanager::DmxPage *m_dmx = nullptr;
    Timelines *m_timelines = nullptr;
    QJsonArray m_timelineKnown;
    QCheckBox *m_oscOn = nullptr;
    QSpinBox *m_oscPort = nullptr;
    QLabel *m_oscStatus = nullptr;
};
