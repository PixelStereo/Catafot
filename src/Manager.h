// The Device Manager of Synop: a rail of kinds (OSC, OSCQuery, MIDI, DMX, Timecode, Audio). Devices and ports are one thing here: a row is a
// device with the endpoint it is patched on, made and removed together. The page of a row shows what pxs-qt gives for its kind: an OSC receiver
// to write to, the tree of an OSCQuery server with its controls, a MIDI port and what comes in, the DMX outputs with the 512-channel grid to send
// and monitor, a timecode read from MIDI (MTC) or audio (LTC) or made here and sent as MTC, LTC and ATC, an audio device and its level.
#pragma once
#include "Common.h"
#include "LogPanel.h"
#include "Messages.h"
#include "Timecodes.h"
#include "Timeline.h"

#include <Fields.h>
#include <pxs/ChannelGrid.h>
#include <pxs/Client.h>
#include <pxs/Devices.h>
#include <pxs/DmxNet.h>
#include <pxs/DmxOut.h>
#include <pxs/Midi.h>
#include <pxs/OutputsPanel.h>
#include <pxs/Timecode.h>

#include "AudioGen.h"
#include "OscListener.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMediaDevices>
#include <QKeyEvent>
#include <QNetworkInterface>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QRegularExpression>
#include <QShortcut>
#include <QUndoCommand>
#include <QUndoStack>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cmath>
#include <map>
#include <set>
#include <QMenu>
#include <QAction>

#include "Aliases.h"
#include "DevicesEdit.h"
#include "IconRail.h"
#include "MidiMonitor.h"
#include "QueryView.h"
#include "RailIcons.h"
#include "RowList.h"


class Manager : public QWidget
{
public:
    std::function<void()> changed; // the DMX outputs were edited (the devices say it themselves)

    Manager(dev::Devices &devices, pxs::dmx::Sender &sender) : m_dev(devices), m_sender(sender), m_timecodes(devices)
    {
        m_devices_audio();
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        m_rail = new IconRail;
        m_stack = new QStackedWidget;
        layout->addWidget(m_rail);
        layout->addWidget(m_stack, 1);
        qApp->installEventFilter(this);
        std::vector<IconRail::Item> items;
        for (const auto &k : kRail) {
            items.push_back({tr(k.name), k.icon, k.switchable, tr(k.tip)});
            if (!k.switchable) continue; // the timeline and the log are added below
            m_stack->addWidget(k.kind == Kind::Dmx ? dmxPage() : listPage(k.kind));
        }
        m_timeline = new Timeline(m_dev);
        m_timelineKnown = m_timeline->toJson();
        m_timeline->muted = [this](Kind kind) { return muted(kind); };
        // The DMX channels of a track are taken as the grid takes them, and all sent once a step
        m_timeline->dmx = [this](int u, int channel, int value) {
            auto &lv = m_level[u];
            auto &over = m_over[u];
            if (lv.isEmpty()) { lv = QByteArray(512, 0); over = QBitArray(512); }
            lv[channel - 1] = char(value);
            over.setBit(channel - 1);
            m_dmxTouched = true;
        };
        m_timeline->dmxRelease = [this](int u, int channel) {
            if (!m_over.count(u) || m_over[u].size() < channel) return;
            m_over[u].clearBit(channel - 1);
            m_level[u][channel - 1] = 0;
            m_dmxTouched = true;
        };
        m_timeline->dmxDone = [this] {
            if (!m_dmxTouched) return;
            m_dmxTouched = false;
            submit();
            showDmx();
        };
        m_timeline->changed = [this] {
            const QJsonObject after = m_timeline->toJson();
            if (!m_restoring && after != m_timelineKnown)
                m_undo.push(new StepEdit(tr("Edit Timeline"), [this, before = m_timelineKnown] { restoreTimeline(before); }, [this, after] { restoreTimeline(after); }));
            m_timelineKnown = after;
            updateRail();
            if (changed) changed();
        };
        m_stack->addWidget(m_timeline);
        m_stack->addWidget(logPage());
        m_rail->setItems(items);
        m_rail->picked = [this](int row) { m_stack->setCurrentIndex(row); };
        m_rail->switchRequested = [this](int row) { if (kRail[row].switchable) setMuted(kRail[row].kind, !muted(kRail[row].kind)); };
        m_rail->menuRequested = [this](int row, const QPoint &at) { railMenu(row, at); };
        new QShortcut(QKeySequence::Undo, this, [this] { m_undo.undo(); });
        new QShortcut(QKeySequence::Redo, this, [this] { m_undo.redo(); });
        m_rail->setCurrent(1);
        connect(&m_dev, &dev::Devices::changed, this, [this] { for (auto &p : m_pages) refresh(p.first); updateRail(); });
        for (auto &p : m_pages) refresh(p.first);
        updateRail();
    }

    QList<pxs::dmx::Output> outputs() const { return m_outputs; }
    Timecodes &timecodes() { return m_timecodes; }
    Timeline &timeline() { return *m_timeline; }
    OscListener &oscInput() { return m_oscIn; }
    QJsonObject oscInputJson() const { return QJsonObject{{"on", m_oscIn.enabled()}, {"port", int(m_oscIn.port())}}; }
    void loadOscInput(const QJsonObject &o)
    {
        const int port = o.value("port").toInt(8000);
        if (m_oscPort) m_oscPort->setValue(port);
        if (o.value("on").toBool()) m_oscIn.enable(quint16(port)); else m_oscIn.stop();
        refreshOscInput();
    }
    void loadTimeline(const QJsonObject &saved) { m_timeline->fromJson(saved); m_timelineKnown = m_timeline->toJson(); } // what was kept: not a step
    IconRail &rail() { return *m_rail; }
    void showPage(int row) { m_rail->setCurrent(row); }
    bool muted(Kind kind) const { return m_muted.count(kind) > 0; }
    // A protocol that is muted is not sent and not heard (see mutedText); what is made is kept. It starts as it was left: not muted
    void setMuted(Kind kind, bool on)
    {
        if (muted(kind) == on) return;
        if (on) m_muted.insert(kind); else m_muted.erase(kind);
        if (kind == Kind::Midi) m_midiIn.setActive(!on);
        if (kind == Kind::Osc) m_oscIn.setActive(!on);
        if (kind == Kind::Timecode) m_timecodes.setMuted(on);
        if (kind == Kind::Dmx) {
            if (on) m_monitor.stop(), m_error = tr("Muted");
            else if (m_restart) m_restart();
            submit(); // the outputs stop, or follow the grid again
            if (m_dmxBody) m_dmxBody->setEnabled(!on);
            if (m_dmxBanner) m_dmxBanner->setVisible(on);
        }
        if (m_pages.count(kind)) { refresh(kind); again(kind); }
        updateRail();
    }
    QUndoStack &undoStack() { return m_undo; } // one step for each device or port made, edited or removed
    // "DMX 1", "DMX 2"…: what the panel names a new output ("Art-Net 1", "sACN 2") says a protocol that the output can change
    static bool numbered(QList<pxs::dmx::Output> &list)
    {
        static const QRegularExpression generic(QStringLiteral("^(Art-Net|sACN) (\\d+)$"));
        bool renamed = false;
        for (auto &o : list)
            if (const auto m = generic.match(o.name); m.hasMatch()) { o.name = QStringLiteral("DMX %1").arg(m.captured(2)); renamed = true; }
        return renamed;
    }
    void setOutputs(const QList<pxs::dmx::Output> &outputs)
    {
        m_outputs = outputs;
        numbered(m_outputs);
        m_panel->setOutputs(m_outputs);
        m_dev.setDmxOutputs({m_outputs.begin(), m_outputs.end()});
        submit();
    }

private:
    // The pages of the rail, in order: the first six are protocols (they can be muted), then the timeline and the log
    struct RailEntry {
        const char *name;
        void (*icon)(QPainter &, const QRectF &);
        const char *tip;
        bool switchable;
        Kind kind;
    };
    static inline const RailEntry kRail[] = {
        {QT_TR_NOOP("OSC"), railicons::osc, QT_TR_NOOP("Receivers to send messages to"), true, Kind::Osc},
        {QT_TR_NOOP("OSCQuery"), railicons::oscquery, QT_TR_NOOP("Servers found on the network, their values and controls"), true, Kind::OscQuery},
        {QT_TR_NOOP("MIDI"), railicons::midi, QT_TR_NOOP("Ports and controllers, and what comes in"), true, Kind::Midi},
        {QT_TR_NOOP("DMX"), railicons::dmx, QT_TR_NOOP("Art-Net and sACN outputs, and the network monitor"), true, Kind::Dmx},
        {QT_TR_NOOP("Timecode"), railicons::timecode, QT_TR_NOOP("Clocks, read from MIDI or audio and sent as MTC, LTC and ATC"), true, Kind::Timecode},
        {QT_TR_NOOP("Audio"), railicons::audio, QT_TR_NOOP("The audio devices of the machine and their level"), true, Kind::Audio},
        {QT_TR_NOOP("Timeline"), railicons::timeline, QT_TR_NOOP("MIDI, OSC and DMX over time: keys or a wave on each track"), false, Kind::Osc},
        {QT_TR_NOOP("Log"), railicons::log, QT_TR_NOOP("Everything that is sent and heard"), false, Kind::Osc},
    };
    // What muting a protocol does, said on its page
    static QString mutedText(Kind kind)
    {
        switch (kind) {
        case Kind::Osc: return tr("Nothing is sent: the messages of the timeline to an OSC port are dropped.");
        case Kind::OscQuery: return tr("The servers are not read: their trees are not shown, and their values are not followed from this window.");
        case Kind::Midi: return tr("Nothing is sent and no input is heard: the ports are let go, the timeline does not send to MIDI.");
        case Kind::Dmx: return tr("No DMX is sent (the outputs stop, as when they are switched off) and the network is not heard.");
        case Kind::Timecode: return tr("No timecode is read or sent (MTC, LTC and NDI stop). The clocks and their settings are kept.");
        case Kind::Audio: return tr("The level of the inputs is not listened to.");
        default: return QString();
        }
    }
    QWidget *mutedPage(Kind kind)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        v->addStretch(1);
        QString name;
        for (const auto &k : kRail) if (k.switchable && k.kind == kind) name = tr(k.name);
        auto *title = new QLabel(tr("%1 is muted").arg(name));
        QFont f = title->font();
        f.setPointSize(f.pointSize() + 6);
        f.setBold(true);
        title->setFont(f);
        title->setAlignment(Qt::AlignCenter);
        auto *text = new QLabel(mutedText(kind));
        text->setWordWrap(true);
        text->setAlignment(Qt::AlignCenter);
        auto *unmute = new QPushButton(tr("Unmute"));
        connect(unmute, &QPushButton::clicked, this, [this, kind] { setMuted(kind, false); });
        v->addWidget(title);
        v->addWidget(text);
        v->addWidget(unmute, 0, Qt::AlignCenter);
        v->addStretch(2);
        return page;
    }
    void railMenu(int row, const QPoint &at)
    {
        QMenu menu;
        if (kRail[row].switchable) {
            const Kind kind = kRail[row].kind;
            auto *mute = menu.addAction(muted(kind) ? tr("Unmute %1").arg(tr(kRail[row].name)) : tr("Mute %1").arg(tr(kRail[row].name)));
            connect(mute, &QAction::triggered, this, [this, kind] { setMuted(kind, !muted(kind)); });
        }
        if (!m_muted.empty()) {
            auto *all = menu.addAction(tr("Unmute everything"));
            connect(all, &QAction::triggered, this, [this] { const auto was = m_muted; for (const Kind kind : was) setMuted(kind, false); });
        }
        if (!menu.isEmpty()) menu.exec(at);
    }
    // The count and the dot of each entry: what is there, and what is doing something
    void updateRail()
    {
        for (int row = 0; row < int(std::size(kRail)); ++row) {
            const RailEntry &k = kRail[row];
            int count = 0;
            bool active = false;
            if (!k.switchable) {
                if (row == 6) count = int(m_timelineKnown.value("timeline").toObject().value("tracks").toArray().size());
            } else if (k.kind == Kind::Dmx) {
                count = int(m_outputs.size());
                for (const auto &o : m_outputs) active = active || o.enabled;
            } else if (k.kind == Kind::Audio) {
                for (const auto *e : m_dev.endpoints()) if (e->kind == Kind::Audio) { ++count; active = active || m_dev.endpointOnline(e->id); }
            } else {
                for (const auto *d : m_dev.all())
                    if (d->kind == k.kind) { ++count; active = active || (k.kind == Kind::Timecode ? m_timecodes.online(d->id) : m_dev.online(d->id)); }
            }
            m_rail->setBadge(row, count);
            m_rail->setActive(row, active);
            m_rail->setOff(row, k.switchable && muted(k.kind));
        }
    }
    struct Page {
        QListWidget *list = nullptr;
        QVBoxLayout *inspector = nullptr;
        QPushButton *remove = nullptr;
        QPointer<QWidget> current;
        QString ports; // the clocks: the MIDI and audio ports their page was made with
    };
    void m_devices_audio()
    {
        m_dev.setAudioLister([](bool inputs) {
            QStringList names;
            for (const auto &d : inputs ? QMediaDevices::audioInputs() : QMediaDevices::audioOutputs()) names << d.description();
            return names;
        });
    }

    // ---- the lists: a row is a device and its endpoint (OSC, OSCQuery, MIDI, timecode) or an endpoint (audio)
    QWidget *listPage(Kind kind)
    {
        Page &p = m_pages[kind];
        auto *page = new QWidget;
        auto *h = new QHBoxLayout(page);
        auto *left = new QWidget;
        auto *lv = new QVBoxLayout(left);
        lv->setContentsMargins(0, 0, 0, 0);
        p.list = new rows::List(hint(kind));
        auto *add = new QPushButton(QStringLiteral("+"));
        p.remove = new QPushButton(QStringLiteral("−"));
        auto *buttons = new QHBoxLayout;
        buttons->addWidget(add);
        buttons->addWidget(p.remove);
        lv->addWidget(p.list, 1);
        lv->addLayout(buttons);
        left->setFixedWidth(220);
        auto *holder = new QWidget;
        p.inspector = new QVBoxLayout(holder);
        p.inspector->setContentsMargins(0, 0, 0, 0);
        h->addWidget(left);
        h->addWidget(holder, 1);
        connect(p.list, &QListWidget::currentItemChanged, this, [this, kind] { inspect(kind); });
        connect(add, &QPushButton::clicked, this, [this, kind] { select(kind, create(kind)); });
        connect(p.remove, &QPushButton::clicked, this, [this, kind] { destroy(kind, current(kind)); });
        return page;
    }
    quint64 current(Kind kind) { auto *i = m_pages[kind].list->currentItem(); return i ? i->data(rows::Id).toULongLong() : 0; }
    // What an empty list says
    QString hint(Kind kind) const
    {
        switch (kind) {
        case Kind::Osc: return tr("No OSC device yet.\nPress + to make a receiver to send messages to.");
        case Kind::OscQuery: return tr("No OSCQuery server found.\nThe ones of the network appear here as they announce themselves; + adds one by host:port.");
        case Kind::Midi: return tr("No MIDI device yet.\nPress + to make one on a port of this machine, or on the virtual port of %1.").arg(QApplication::applicationName());
        case Kind::Timecode: return tr("No timecode yet.\nPress + to make a clock, or to read one from MIDI (MTC) or audio (LTC).");
        case Kind::Audio: return tr("No audio device yet.\nPress + to choose one of this machine: its level shows, and a timecode can be sent on it.");
        default: return QString();
        }
    }
    // Where a row is: the address of an OSC device, the port of a MIDI one, what a timecode reads or makes, the audio device
    QString subtitle(Kind kind, quint64 id) const
    {
        const auto *e = m_dev.endpoint(kind == Kind::Audio ? id : endpointOf(id));
        switch (kind) {
        case Kind::Osc:
        case Kind::OscQuery: return e ? QStringLiteral("%1:%2").arg(q(e->host)).arg(e->port) : QString();
        case Kind::Midi:
            if (!e) return QString();
            return e->isVirtual() ? tr("Virtual port") : e->midiPort.empty() ? tr("First port of the machine") : q(e->midiPort);
        case Kind::Audio: return !e || e->audioDevice.empty() || e->audioDevice == "@default" ? tr("System default") : q(e->audioDevice);
        case Kind::Timecode: {
            const auto *d = m_dev.find(id);
            if (d)
                for (const auto &p : d->patches)
                    if (p.direction == Direction::In)
                        if (const auto *in = m_dev.endpoint(p.endpoint)) return tr("%1 · %2").arg(in->kind == Kind::Midi ? tr("MTC") : tr("LTC"), q(in->name));
            return tr("%1 · generator").arg(Timecode::rateName(m_timecodes.settings(id).rate));
        }
        default: return QString();
        }
    }
    void select(Kind kind, quint64 id)
    {
        auto *list = m_pages[kind].list;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(rows::Id).toULongLong() == id) list->setCurrentRow(i);
    }
    void refresh(Kind kind)
    {
        Page &p = m_pages[kind];
        if (!p.list) return;
        const quint64 now = current(kind);
        const QSignalBlocker block(p.list);
        p.list->clear();
        const auto add = [&](quint64 id, const QString &name, bool online) {
            auto *item = new QListWidgetItem(name, p.list);
            item->setData(rows::Id, qulonglong(id));
            item->setData(rows::Online, online);
            item->setData(rows::Subtitle, subtitle(kind, id));
            if (id == now) p.list->setCurrentItem(item);
        };
        if (kind == Kind::Audio) {
            for (const auto *e : m_dev.endpoints())
                if (e->kind == Kind::Audio) add(e->id, q(e->name), m_dev.endpointOnline(e->id));
        } else {
            for (const auto *d : m_dev.all())
                if (d->kind == kind) add(d->id, q(d->name), kind == Kind::Timecode ? m_timecodes.online(d->id) : m_dev.online(d->id));
        }
        p.remove->setEnabled(current(kind) != 0);
        // The list was rebuilt in silence: the page follows when its row is gone (removed, or a server that left the network), and the
        // one of a clock when the ports it offers change. Otherwise it stays, with what is being typed in it
        const bool selection = current(kind) != now;
        bool ports = false;
        if (kind == Kind::Timecode) {
            QString offered;
            for (const auto *e : m_dev.endpoints())
                if (e->kind == Kind::Midi || e->kind == Kind::Audio)
                    offered += QStringLiteral("%1/%2/%3;").arg(e->id).arg(q(e->name), q(e->audioDevice));
            ports = offered != p.ports;
            p.ports = offered;
        }
        if (selection || (ports && current(kind))) again(kind);
    }
    quint64 endpointOf(quint64 device) const
    {
        const auto *d = m_dev.find(device);
        return d && !d->patches.empty() ? d->patches.front().endpoint : 0;
    }
    quint64 create(Kind kind)
    {
        if (kind == Kind::OscQuery) {
            const QString hp = QInputDialog::getText(this, tr("OSCQuery server"), tr("host:port"));
            const int colon = hp.lastIndexOf(QLatin1Char(':'));
            quint64 id = 0;
            if (colon > 0) edit(tr("New OSCQuery Server"), [&] { id = m_dev.addOscQuery(hp.left(colon), hp.mid(colon + 1).toUShort()); });
            return id;
        }
        quint64 id = 0;
        edit(tr("New Device"), [&] { id = make(kind); });
        return id;
    }
    quint64 make(Kind kind)
    {
        auto endpoint = pxs::core::device::defaultEndpoint(kind);
        if (kind == Kind::Timecode) {
            auto device = pxs::core::device::defaultDevice(kind);
            return device ? m_dev.add(*device) : 0;
        }
        if (!endpoint) return 0;
        const quint64 eid = m_dev.addEndpoint(*endpoint);
        if (kind == Kind::Audio) return eid;
        auto device = pxs::core::device::defaultDevice(kind);
        if (!device) return 0;
        device->patches = {Patch{eid, Direction::Out}};
        if (kind == Kind::Midi) device->patches.push_back(Patch{eid, Direction::In});
        return m_dev.add(*device);
    }
    void destroy(Kind kind, quint64 id)
    {
        if (!id) return;
        edit(tr("Remove Device"), [&] {
            if (kind == Kind::Audio) return m_dev.removeEndpoint(id);
            const quint64 eid = endpointOf(id);
            m_dev.remove(id);
            if (eid && kind != Kind::Timecode) m_dev.removeEndpoint(eid);
        });
    }
    void editDevice(quint64 id, const std::function<void(pxs::core::device::Device &)> &change)
    {
        if (const auto *d = m_dev.find(id)) { auto copy = *d; change(copy); edit(tr("Edit Device"), [&] { m_dev.set(copy); }); }
    }
    void editEndpoint(quint64 id, const std::function<void(pxs::core::device::Endpoint &)> &change)
    {
        if (const auto *e = m_dev.endpoint(id)) { auto copy = *e; change(copy); edit(tr("Edit Port"), [&] { m_dev.setEndpoint(copy); }); }
    }
    void restoreOutputs(const QList<pxs::dmx::Output> &outputs)
    {
        m_restoring = true;
        setOutputs(outputs);
        m_restoring = false;
        if (changed) changed();
    }
    void restoreTimeline(const QJsonObject &saved)
    {
        m_restoring = true;
        m_timeline->fromJson(saved);
        m_restoring = false;
        m_timelineKnown = m_timeline->toJson();
        if (changed) changed();
    }
    // One undo step: what `change` did to the devices and the ports, named `what`
    void edit(const QString &what, const std::function<void()> &change)
    {
        if (m_editing) return change(); // inside a step already: it is part of it
        m_editing = true;
        DevicesEdit::Snapshot before{m_dev.state(), m_timecodes.snapshot()};
        change();
        m_editing = false;
        DevicesEdit::Snapshot after{m_dev.state(), m_timecodes.snapshot()};
        if (before != after)
            m_undo.push(new DevicesEdit(m_dev, m_timecodes, std::move(before), std::move(after), what, [this] {
                for (const auto &p : m_pages) again(p.first);
                if (changed) changed();
            }));
    }
    void again(Kind kind) { QTimer::singleShot(0, this, [this, kind] { inspect(kind); }); } // the page of the row, made again

    // ---- the page of a row
    void inspect(Kind kind)
    {
        Page &p = m_pages[kind];
        delete p.current;
        p.remove->setEnabled(current(kind) != 0);
        const quint64 id = current(kind);
        if (muted(kind)) { p.current = mutedPage(kind); p.inspector->addWidget(p.current); return; }
        if (!id) return;
        QWidget *w = kind == Kind::Osc ? oscPage(id) : kind == Kind::OscQuery ? queryPage(id) : kind == Kind::Midi ? midiPage(id)
                   : kind == Kind::Timecode ? timecodePage(id) : audioPage(id);
        p.current = w;
        p.inspector->addWidget(w);
    }
    // A name field that names the device and its endpoint alike
    QLineEdit *nameField(QFormLayout *form, quint64 id, Kind kind)
    {
        auto *name = new QLineEdit(q(kind == Kind::Audio ? m_dev.endpoint(id)->name : m_dev.find(id)->name));
        connect(name, &QLineEdit::editingFinished, this, [this, id, name, kind] {
            const std::string n = name->text().toStdString();
            edit(tr("Rename"), [&] { // the device and its port, one step
                if (kind == Kind::Audio) return editEndpoint(id, [&](auto &e) { e.name = n; });
                editDevice(id, [&](auto &d) { d.name = n; });
                if (const quint64 eid = endpointOf(id); eid && kind != Kind::Timecode) editEndpoint(eid, [&](auto &e) { e.name = n; });
            });
        });
        form->addRow(tr("Name"), name);
        return name;
    }
    void hostPort(QFormLayout *form, quint64 eid, Kind kind)
    {
        const auto *e = m_dev.endpoint(eid);
        if (!e) return;
        auto *host = new QLineEdit(q(e->host));
        auto *port = new QSpinBox;
        port->setRange(1, 65535);
        port->setValue(e->port);
        host->setEnabled(e->manual);
        port->setEnabled(e->manual);
        form->addRow(tr("Host"), host);
        form->addRow(tr("Port"), port);
        const auto apply = [this, eid, host, port, kind] {
            editEndpoint(eid, [&](auto &e) { e.host = host->text().toStdString(); e.port = quint16(port->value()); });
            if (kind == Kind::OscQuery) again(kind);
        };
        connect(host, &QLineEdit::editingFinished, this, apply);
        connect(port, &QSpinBox::editingFinished, this, apply);
    }
    QLabel *statusLabel(QWidget *page, QFormLayout *form, quint64 id, Kind kind)
    {
        auto *status = new QLabel;
        const auto update = [this, status, id, kind] {
            status->setText(kind == Kind::Audio ? m_dev.endpointStatus(id) : m_dev.status(id));
        };
        update();
        connect(&m_dev, &dev::Devices::changed, page, update);
        form->addRow(tr("State"), status);
        return status;
    }

    QWidget *oscPage(quint64 id)
    {
        auto *page = new QWidget;
        auto *form = new QFormLayout(page);
        const quint64 eid = endpointOf(id);
        nameField(form, id, Kind::Osc);
        hostPort(form, eid, Kind::Osc);
        statusLabel(page, form, id, Kind::Osc);
        auto *path = new QLineEdit(QStringLiteral("/test"));
        auto *value = new NumberBox;
        value->setRange(-1e9, 1e9);
        auto *send = new QPushButton(tr("Send"));
        auto *row = new QHBoxLayout;
        row->addWidget(path, 1);
        row->addWidget(value);
        row->addWidget(send);
        form->addRow(tr("Message"), row);
        const auto go = [this, eid, path, value] {
            logEvent(EventLog::OscOut, [&] { return QStringLiteral("%1 %2 = %3").arg(q(m_dev.endpoint(eid)->host) + QLatin1Char(':') + QString::number(m_dev.endpoint(eid)->port), path->text()).arg(value->value()); });
            m_dev.sendTo(eid, path->text(), 'f', value->value());
        };
        connect(send, &QPushButton::clicked, this, go);
        connect(path, &QLineEdit::returnPressed, this, go);
        return page;
    }

    QWidget *queryPage(quint64 id)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        const quint64 eid = endpointOf(id);
        nameField(form, id, Kind::OscQuery);
        hostPort(form, eid, Kind::OscQuery);
        statusLabel(page, form, id, Kind::OscQuery);
        v->addLayout(form);
        if (const auto *e = m_dev.endpoint(eid)) v->addWidget(new QueryView(q(e->host), e->port), 1);
        return page;
    }

    QWidget *midiPage(quint64 id)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        const quint64 eid = endpointOf(id);
        nameField(form, id, Kind::Midi);
        const auto *e = m_dev.endpoint(eid);
        auto *port = new QComboBox;
        QStringList names = pxs::midi::inputNames();
        for (const QString &n : pxs::midi::outputNames())
            if (!names.contains(n)) names << n;
        port->addItem(tr("First port of the machine"), QString());
        port->addItem(tr("Virtual port of Synop"), QString::fromLatin1(pxs::core::device::kVirtualMidiPort));
        for (const QString &n : names) port->addItem(n, n);
        port->setCurrentIndex(std::max(0, port->findData(e ? q(e->midiPort) : QString())));
        form->addRow(tr("Port"), port);
        connect(port, &QComboBox::activated, this, [this, eid, port] { editEndpoint(eid, [&](auto &e) { e.midiPort = port->currentData().toString().toStdString(); }); again(Kind::Midi); });
        const auto *d = m_dev.find(id);
        auto *in = new QCheckBox(tr("In")), *out = new QCheckBox(tr("Out"));
        for (const auto &p : d->patches) (p.direction == Direction::In ? in : out)->setChecked(true);
        auto *directions = new QHBoxLayout;
        directions->addWidget(in);
        directions->addWidget(out);
        directions->addStretch(1);
        form->addRow(tr("Patched"), directions);
        const auto patch = [this, id, eid, in, out] {
            editDevice(id, [&](auto &d) {
                d.patches.clear();
                if (in->isChecked()) d.patches.push_back(Patch{eid, Direction::In});
                if (out->isChecked()) d.patches.push_back(Patch{eid, Direction::Out});
            });
        };
        connect(in, &QCheckBox::toggled, this, patch);
        connect(out, &QCheckBox::toggled, this, patch);
        statusLabel(page, form, id, Kind::Midi);
        v->addLayout(form);
        // A control change to send, to try a port (what comes in and goes out is in the Log)
        auto *channel = new QSpinBox, *number = new QSpinBox, *level = new QSpinBox;
        channel->setRange(1, 16);
        number->setRange(0, 127);
        level->setRange(0, 127);
        channel->setPrefix(tr("ch "));
        number->setPrefix(tr("CC "));
        auto *send = new QPushButton(tr("Send"));
        auto *row = new QHBoxLayout;
        for (QWidget *w : {static_cast<QWidget *>(channel), static_cast<QWidget *>(number), static_cast<QWidget *>(level), static_cast<QWidget *>(send)}) row->addWidget(w);
        row->addStretch(1);
        form->addRow(tr("Message"), row);
        auto *problem = new QLabel(pxs::midi::available() ? QString() : tr("This build has no MIDI backend."));
        form->addRow(QString(), problem);
        auto output = std::make_shared<std::shared_ptr<pxs::midi::Output>>();
        const QString portName = e ? q(e->midiPort) : QString();
        connect(send, &QPushButton::clicked, this, [this, eid, portName, channel, number, level, problem, output] {
            QString err;
            if (!*output) {
                const auto *e = m_dev.endpoint(eid);
                if (e && e->isVirtual()) *output = pxs::midi::virtualOutput(q(pxs::core::device::virtualPortName(*e, Direction::Out)), &err);
                else if (auto o = std::make_shared<pxs::midi::Output>(); o->open(portName, &err)) *output = o;
            }
            if (!*output) return problem->setText(err.isEmpty() ? tr("The port cannot be opened.") : err);
            problem->clear();
            const auto message = pxs::midi::controlChange(channel->value(), number->value(), level->value() / 127.0);
            (*output)->send(message);
            const auto *sent = m_dev.endpoint(eid);
            const QString to = sent && sent->isVirtual() ? q(pxs::core::device::virtualPortName(*sent, Direction::Out)) : portName;
            logEvent(EventLog::MidiOut, [&] { return to + QStringLiteral(" · ") + midiText(message.data(), message.size()); });
        });
        return page;
    }

    QWidget *timecodePage(quint64 id)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        nameField(form, id, Kind::Timecode);
        const auto *d = m_dev.find(id);
        if (!d) return page;
        quint64 in = 0;
        for (const auto &p : d->patches)
            if (p.direction == Direction::In) in = p.endpoint;

        auto *source = new QComboBox;
        source->addItem(tr("Generator"), qulonglong(0));
        const QStringList inputs = m_dev.audioDeviceNames(true), outputs = m_dev.audioDeviceNames(false);
        for (const auto *e : m_dev.endpoints()) {
            if (e->kind == Kind::Midi) source->addItem(tr("MTC · %1").arg(q(e->name)), qulonglong(e->id));
            if (e->kind == Kind::Audio && (e->audioDevice == "@default" || inputs.contains(q(e->audioDevice)))) source->addItem(tr("LTC · %1").arg(q(e->name)), qulonglong(e->id));
        }
        source->setCurrentIndex(std::max(0, source->findData(qulonglong(in))));
        form->addRow(tr("Source"), source);
        connect(source, &QComboBox::activated, this, [this, id, source] {
            const quint64 eid = source->currentData().toULongLong();
            editDevice(id, [&](auto &d) {
                d.patches.erase(std::remove_if(d.patches.begin(), d.patches.end(), [](const Patch &p) { return p.direction == Direction::In; }), d.patches.end());
                if (eid) d.patches.push_back(Patch{eid, Direction::In});
            });
            again(Kind::Timecode);
        });

        if (in) {
            form->addRow(tr("Listening to"), new QLabel(m_timecodes.listening(id)));
        } else {
            const auto s = m_timecodes.settings(id);
            auto *rate = new QComboBox;
            for (int r = 0; r < 4; ++r) rate->addItem(Timecode::rateName(TcRate(r)));
            rate->setCurrentIndex(int(s.rate));
            auto *start = new QLineEdit(s.start);
            auto *run = new QCheckBox(tr("Run"));
            run->setChecked(s.run);
            auto *back = new QPushButton(tr("Back to start"));
            auto *row = new QHBoxLayout;
            row->addWidget(run);
            row->addWidget(back);
            row->addStretch(1);
            form->addRow(tr("Rate"), rate);
            form->addRow(tr("Start"), start);
            form->addRow(QString(), row);
            const auto apply = [this, id, rate, start, run] {
                auto s = m_timecodes.settings(id);
                s.rate = TcRate(rate->currentIndex());
                if (Timecode::parse(start->text(), s.rate)) s.start = start->text();
                else start->setText(s.start);
                s.run = run->isChecked();
                edit(tr("Edit Timecode"), [&] { m_timecodes.setSettings(id, s); });
                if (changed) changed();
            };
            connect(rate, &QComboBox::activated, this, apply);
            connect(start, &QLineEdit::editingFinished, this, apply);
            connect(run, &QCheckBox::toggled, this, apply);
            connect(back, &QPushButton::clicked, this, [this, id] { m_timecodes.locate(id); });
        }
        v->addLayout(form);

        auto *clock = new QLabel(m_timecodes.text(id));
        QFont f = clock->font();
        f.setPointSize(48);
        f.setFamilies({QStringLiteral("Menlo"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
        clock->setFont(f);
        clock->setAlignment(Qt::AlignCenter);
        v->addWidget(clock, 1);

        // Where it is sent: MTC on MIDI ports, LTC on a channel of audio outputs, ATC in an NDI source
        auto *sends = new QFormLayout;
        v->addWidget(new QLabel(tr("Send to")));
        v->addLayout(sends);
        std::vector<std::pair<QLabel *, Patch>> states;
        bool anyAudio = false;
        for (const auto *e : m_dev.endpoints()) {
            const bool midi = e->kind == Kind::Midi;
            if (!midi && !(e->kind == Kind::Audio && (e->audioDevice == "@default" || outputs.contains(q(e->audioDevice))))) continue;
            anyAudio = anyAudio || !midi;
            Patch patch{e->id, Direction::Out};
            bool on = false;
            for (const auto &p : d->patches)
                if (p.direction == Direction::Out && p.endpoint == e->id) { patch = p; on = true; }
            auto *box = new QCheckBox((midi ? tr("MTC · %1") : tr("LTC · %1")).arg(q(e->name)));
            box->setChecked(on);
            auto *channel = new QSpinBox;
            channel->setRange(1, 64);
            channel->setPrefix(tr("channel "));
            channel->setValue(patch.channel);
            channel->setVisible(!midi);
            auto *state = new QLabel;
            auto *row = new QHBoxLayout;
            row->addWidget(channel);
            row->addWidget(state, 1);
            sends->addRow(box, row);
            if (on) states.push_back({state, patch});
            const quint64 eid = e->id;
            const auto apply = [this, id, eid, box, channel] {
                editDevice(id, [&](auto &d) {
                    d.patches.erase(std::remove_if(d.patches.begin(), d.patches.end(), [eid](const Patch &p) { return p.direction == Direction::Out && p.endpoint == eid; }), d.patches.end());
                    if (box->isChecked()) {
                        Patch p{eid, Direction::Out};
                        p.channel = channel->value();
                        d.patches.push_back(p);
                    }
                });
                again(Kind::Timecode);
            };
            connect(box, &QCheckBox::toggled, this, apply);
            connect(channel, &QSpinBox::editingFinished, this, [apply, box, channel, was = patch.channel] { if (box->isChecked() && channel->value() != was) apply(); });
        }
        auto *ndiBox = new QCheckBox(tr("ATC · NDI"));
        ndiBox->setChecked(m_timecodes.settings(id).ndi);
        auto *ndiState = new QLabel;
        sends->addRow(ndiBox, ndiState);
        connect(ndiBox, &QCheckBox::toggled, this, [this, id](bool on) {
            auto s = m_timecodes.settings(id);
            s.ndi = on;
            edit(tr("Edit Timecode"), [&] { m_timecodes.setSettings(id, s); });
            if (changed) changed();
        });
        if (!anyAudio) sends->addRow(new QLabel(tr("LTC: add an audio output in Audio")));

        auto *refresh = new QTimer(page);
        connect(refresh, &QTimer::timeout, page, [this, id, clock, states, ndiState] {
            clock->setText(m_timecodes.text(id));
            for (const auto &[label, patch] : states) label->setText(m_timecodes.status(id, patch));
            ndiState->setText(m_timecodes.ndiStatus(id));
        });
        refresh->start(40);
        return page;
    }

    QWidget *audioPage(quint64 eid)
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        nameField(form, eid, Kind::Audio);
        // One line for each device of the machine, said to be an input, an output or both: the name is what the endpoint keeps
        auto *device = new QComboBox;
        device->addItem(tr("System default"), QStringLiteral("@default"));
        const QStringList inputs = m_dev.audioDeviceNames(true), outputs = m_dev.audioDeviceNames(false);
        QStringList names = inputs;
        for (const QString &n : outputs) if (!names.contains(n)) names << n;
        for (const QString &n : names)
            device->addItem(inputs.contains(n) && outputs.contains(n) ? tr("%1 (in/out)").arg(n) : inputs.contains(n) ? tr("%1 (in)").arg(n) : tr("%1 (out)").arg(n), n);
        const auto *e = m_dev.endpoint(eid);
        const QString kept = e ? q(e->audioDevice) : QString();
        if (!kept.isEmpty() && device->findData(kept) < 0) device->addItem(tr("%1 (not here)").arg(kept), kept); // unplugged: still what the endpoint holds
        device->setCurrentIndex(std::max(0, device->findData(kept)));
        form->addRow(tr("Device"), device);
        statusLabel(page, form, eid, Kind::Audio);
        connect(device, &QComboBox::activated, this, [this, eid, device] { editEndpoint(eid, [&](auto &e) { e.audioDevice = device->currentData().toString().toStdString(); }); again(Kind::Audio); });
        v->addLayout(form);
        // The level of what comes in (in dB: the bar, the peak that is held a second, and a red mark when it reached full scale)
        auto *level = new QProgressBar;
        level->setRange(0, 1000);
        level->setTextVisible(false);
        auto *reading = new QLabel(QStringLiteral("—"));
        v->addWidget(new QLabel(tr("Input level")));
        v->addWidget(level);
        v->addWidget(reading);
        // The signal to send: on the output of the device, on one channel or both. It starts low
        auto *test = new QGroupBox(tr("Test signal"));
        auto *tf = new QFormLayout(test);
        auto *signal = new QComboBox;
        signal->addItem(tr("Pink noise"), int(audiogen::Signal::Pink));
        signal->addItem(tr("White noise"), int(audiogen::Signal::White));
        signal->addItem(tr("Tone"), int(audiogen::Signal::Tone));
        signal->addItem(tr("Beep"), int(audiogen::Signal::Beep));
        auto *freq = new QSpinBox;
        freq->setRange(20, 20000);
        freq->setValue(1000);
        freq->setSuffix(tr(" Hz"));
        auto *gain = new QSpinBox;
        gain->setRange(-80, 0);
        gain->setValue(-30);
        gain->setSuffix(tr(" dB"));
        auto *chans = new QComboBox;
        chans->addItem(tr("Left and right"), int(audiogen::Channels::Both));
        chans->addItem(tr("Left"), int(audiogen::Channels::Left));
        chans->addItem(tr("Right"), int(audiogen::Channels::Right));
        auto *play = new QPushButton(tr("Play"));
        play->setCheckable(true);
        auto *fail = new QLabel;
        tf->addRow(tr("Signal"), signal);
        tf->addRow(tr("Frequency"), freq);
        tf->addRow(tr("Level"), gain);
        tf->addRow(tr("Channels"), chans);
        tf->addRow(play);
        tf->addRow(fail);
        v->addWidget(test);
        v->addStretch(1);
        auto *player = new audiogen::Player(page);
        const auto apply = [=] {
            const auto sig = audiogen::Signal(signal->currentData().toInt());
            freq->setEnabled(sig == audiogen::Signal::Tone || sig == audiogen::Signal::Beep);
            player->configure(sig, freq->value(), gain->value(), audiogen::Channels(chans->currentData().toInt()));
        };
        apply();
        for (auto *w : {static_cast<QWidget *>(signal), static_cast<QWidget *>(chans)}) connect(static_cast<QComboBox *>(w), &QComboBox::currentIndexChanged, this, apply);
        connect(freq, &QSpinBox::valueChanged, this, apply);
        connect(gain, &QSpinBox::valueChanged, this, apply);
        connect(play, &QPushButton::toggled, this, [=](bool on) {
            if (on) {
                const QString name = device->currentData().toString();
                if (!player->start(name, audiogen::Signal(signal->currentData().toInt()), freq->value(), gain->value(), audiogen::Channels(chans->currentData().toInt()))) {
                    fail->setText(player->error);
                    const QSignalBlocker b(play);
                    play->setChecked(false);
                    return;
                }
                fail->clear();
                apply();
            } else {
                player->stop();
            }
            play->setText(on ? tr("Stop") : tr("Play"));
        });
        const QString chosen = device->currentData().toString();
        const bool hasOutput = chosen == QLatin1String("@default") || outputs.contains(chosen);
        test->setVisible(hasOutput);
        // The system's default input, or a device that has inputs (not an output only)
        if (e && (chosen == QLatin1String("@default") || inputs.contains(chosen))) {
            auto *tap = new AudioTap(q(e->audioDevice), page);
            struct Peak { double db = -120; QElapsedTimer since; bool clipped = false; };
            auto peak = std::make_shared<Peak>();
            peak->since.start();
            tap->setCallback([level, reading, peak](const float *s, size_t n) {
                double sum = 0, top = 0;
                for (size_t i = 0; i < n; ++i) { sum += double(s[i]) * s[i]; top = std::max(top, double(std::fabs(s[i]))); }
                const auto db = [](double x) { return x > 1e-6 ? 20 * std::log10(x) : -120.0; };
                const double rms = db(n ? std::sqrt(sum / double(n)) : 0), pk = db(top);
                if (pk >= peak->db || peak->since.elapsed() > 1000) { peak->db = pk; peak->since.restart(); }
                if (top >= 0.999) peak->clipped = true;
                level->setValue(int(std::clamp((rms + 60) / 60, 0.0, 1.0) * 1000));
                reading->setText(QStringLiteral("%1 dB   peak %2 dB%3").arg(rms, 0, 'f', 1).arg(peak->db, 0, 'f', 1).arg(peak->clipped ? QStringLiteral("   ● clip") : QString()));
                reading->setStyleSheet(peak->clipped ? QStringLiteral("color: #d33") : QString());
                if (peak->since.elapsed() > 1000) peak->clipped = false;
            });
        }
        return page;
    }

    // Every key press and release of the application, one line each
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease) {
            const auto *k = static_cast<QKeyEvent *>(e);
            if (!(k->key() == Qt::Key_unknown && k->text().isEmpty()))
                logEvent(EventLog::Keyboard, [&] {
                    const QString name = QKeySequence(k->key() | int(k->modifiers() & ~Qt::KeypadModifier)).toString(QKeySequence::NativeText);
                    return QStringLiteral("%1 = %2%3").arg(name.isEmpty() ? QStringLiteral("0x%1").arg(k->key(), 0, 16) : name).arg(e->type() == QEvent::KeyPress ? 1 : 0).arg(k->isAutoRepeat() ? QStringLiteral(" (auto-repeat)") : QString());
                });
        }
        return QWidget::eventFilter(o, e);
    }

    // The interfaces that are up, as the list offers them. True when the one chosen is not the one that was (it went away): listening starts again
    bool fillInterfaces()
    {
        QStringList labels;
        QList<int> indexes;
        for (const auto &n : QNetworkInterface::allInterfaces()) {
            if (!n.flags().testFlag(QNetworkInterface::IsUp)) continue;
            for (const auto &e : n.addressEntries())
                if (e.ip().protocol() == QAbstractSocket::IPv4Protocol) {
                    labels << QStringLiteral("%1 · %2").arg(n.humanReadableName(), e.ip().toString());
                    indexes << n.index();
                }
        }
        QStringList have;
        for (int i = 0; i < m_iface->count(); ++i) have << m_iface->itemText(i);
        if (labels == have) return false;
        const QString kept = m_iface->currentText();
        const QSignalBlocker block(m_iface);
        m_iface->clear();
        for (int i = 0; i < labels.size(); ++i) m_iface->addItem(labels[i], indexes[i]);
        int at = labels.indexOf(kept);
        if (at < 0)
            for (int i = 0; i < labels.size() && at < 0; ++i)
                if (!labels[i].contains(QLatin1String("127.0.0.1"))) at = i; // the first that is not the machine itself
        m_iface->setCurrentIndex(std::max(0, at));
        return m_iface->currentText() != kept;
    }

    // The Log, with what listens for the OSC that arrives over it
    QWidget *logPage()
    {
        auto *page = new QWidget;
        auto *v = new QVBoxLayout(page);
        v->setContentsMargins(0, 0, 0, 0);
        auto *bar = new QHBoxLayout;
        bar->setContentsMargins(8, 6, 8, 0);
        m_oscOn = new QCheckBox(tr("Listen to OSC on UDP port"));
        m_oscOn->setToolTip(tr("Every OSC message that arrives on this port is a line of the Log (OSC IN): its sender, its address and its typed arguments"));
        m_oscPort = new QSpinBox;
        m_oscPort->setRange(0, 65535);
        m_oscPort->setValue(8000);
        m_oscPort->setToolTip(tr("0: any free port"));
        m_oscStatus = new QLabel;
        bar->addWidget(m_oscOn);
        bar->addWidget(m_oscPort);
        bar->addWidget(m_oscStatus, 1);
        v->addLayout(bar);
        v->addWidget(new LogPanel, 1);
        const auto apply = [this] {
            if (m_oscOn->isChecked()) m_oscIn.enable(quint16(m_oscPort->value())); else m_oscIn.stop();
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
        if (!m_oscOn) return;
        const QSignalBlocker block(m_oscOn);
        m_oscOn->setChecked(m_oscIn.enabled());
        QString text;
        if (!m_oscIn.enabled()) text = tr("Not listening");
        else if (muted(Kind::Osc)) text = tr("OSC is muted");
        else if (!m_oscIn.error().isEmpty()) text = tr("Cannot listen: %1").arg(m_oscIn.error());
        else text = tr("Listening on port %1 · %2 messages").arg(m_oscIn.port()).arg(m_oscIn.received());
        m_oscStatus->setText(text);
        if (m_oscIn.listening() && m_oscPort && m_oscPort->value() == 0) { const QSignalBlocker b(m_oscPort); m_oscPort->setValue(m_oscIn.port()); }
    }

    // ---- DMX: the outputs, and the 512 channels of a universe to monitor and to send
    QWidget *dmxPage()
    {
        auto *page = new QSplitter(Qt::Vertical);
        m_panel = new pxs::dmx::OutputsPanel;
        m_panel->setDefaultSourceName(QStringLiteral("Synop"));
        m_panel->setStateSource([this](quint64 id) { return m_sender.state(id); });
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(m_panel);
        auto *bottom = new QWidget;
        auto *v = new QVBoxLayout(bottom);
        // What is heard: the interface, the protocol and the universe, as the network numbers them (Art-Net from 0, sACN from 1)
        auto *bar = new QHBoxLayout;
        m_iface = new QComboBox;
        fillInterfaces();
        m_proto = new QComboBox;
        m_proto->addItems({QStringLiteral("Art-Net"), QStringLiteral("sACN")});
        m_universe = new QSpinBox;
        m_universe->setPrefix(tr("Universe "));
        m_universe->setRange(0, 32767);
        m_mode = new QComboBox;
        m_mode->addItems({QStringLiteral("HTP"), QStringLiteral("LTP")});
        m_listen = new QCheckBox(tr("Listen"));
        m_listen->setChecked(true);
        m_activeOnly = new QCheckBox(tr("Active channels only"));
        auto *releaseAll = new QPushButton(tr("Release overrides"));
        releaseAll->setToolTip(tr("Every channel set here follows the network again"));
        for (QWidget *w : {static_cast<QWidget *>(m_iface), static_cast<QWidget *>(m_proto), static_cast<QWidget *>(m_universe), static_cast<QWidget *>(m_mode), static_cast<QWidget *>(m_listen), static_cast<QWidget *>(m_activeOnly), static_cast<QWidget *>(releaseAll)}) bar->addWidget(w);
        bar->addStretch(1);
        m_signal = new QLabel;
        bar->addWidget(m_signal);
        m_grid = new pxs::dmx::ChannelGrid;
        m_grid->setEditable(true);
        m_sources = new QListWidget;
        m_sources->setMaximumHeight(90);
        m_sources->setToolTip(tr("The universes heard: click one to look at it"));
        m_diag = new QLabel;
        m_diag->setWordWrap(true);
        v->addLayout(bar);
        v->addWidget(m_sources);
        v->addWidget(m_grid, 1);
        v->addWidget(m_diag);
        page->addWidget(scroll);
        page->addWidget(bottom);
        page->setSizes({240, 460});
        m_dev.setDmxSender(&m_sender);
        m_dev.setDmxStateSource([this](quint64 id) { return m_sender.state(id); });
        m_monitor.setOwnSource([this](const pxs::dmx::Frame &f, const QHostAddress &a, quint16 p) { return m_sender.ownsFrame(f, a, p); });
        m_monitor.setOwnLabel(tr("Synop output"));
        connect(&m_monitor, &pxs::dmx::Monitor::logged, this, [](const QString &line) { logEvent(EventLog::DmxIn, [&] { return line; }); });
        const auto startListening = [this] {
            m_monitor.stop();
            if (!m_listen->isChecked()) { m_error = tr("Not listening"); return; }
            QString err;
            const auto net = QNetworkInterface::interfaceFromIndex(m_iface->currentData().toInt());
            if (!net.isValid() || !m_monitor.start(net, &err)) { m_error = err.isEmpty() ? tr("No network interface") : err; return; }
            m_error.clear();
            m_autoSelect = true;
            if (m_proto->currentIndex() == 1 && !m_monitor.listenTo(m_universe->value(), &err)) m_error = err;
        };
        const auto setProtocol = [this](int proto) {
            const QSignalBlocker block(m_universe);
            m_universe->setRange(proto ? 1 : 0, proto ? 63999 : 32767);
        };
        const auto join = [this] { QString e; if (m_listen->isChecked() && m_proto->currentIndex() == 1 && !m_monitor.listenTo(m_universe->value(), &e)) m_error = e; };
        m_restart = startListening;
        auto *looking = new QTimer(this); // a cable plugged in is offered, one unplugged is let go
        connect(looking, &QTimer::timeout, this, [this] { if (fillInterfaces()) m_restart(); });
        looking->start(3000);
        connect(m_iface, &QComboBox::activated, this, startListening);
        connect(m_listen, &QCheckBox::toggled, this, startListening);
        connect(m_proto, &QComboBox::activated, this, [this, setProtocol, join](int proto) { m_autoSelect = false; setProtocol(proto); join(); showDmx(); });
        connect(m_universe, &QSpinBox::valueChanged, this, [this, join] { m_autoSelect = false; join(); showDmx(); });
        connect(m_mode, &QComboBox::activated, this, [this](int mode) { m_modes[netKey()] = mode; showDmx(); });
        connect(m_activeOnly, &QCheckBox::toggled, m_grid, &pxs::dmx::ChannelGrid::setActiveOnly);
        connect(m_sources, &QListWidget::itemClicked, this, [this, setProtocol, join](QListWidgetItem *item) {
            const int proto = item->data(Qt::UserRole).toInt(), net = item->data(Qt::UserRole + 1).toInt();
            m_autoSelect = false;
            { const QSignalBlocker block(m_proto); m_proto->setCurrentIndex(proto); }
            setProtocol(proto);
            { const QSignalBlocker block(m_universe); m_universe->setValue(net); }
            join();
            showDmx();
        });
        connect(releaseAll, &QPushButton::clicked, this, [this] {
            for (auto &[u, over] : m_over) {
                over.fill(false);
                if (m_level.count(u)) m_level[u] = QByteArray(512, 0);
            }
            m_grid->closeEditor();
            submit();
            showDmx();
        });
        startListening();
        connect(m_panel, &pxs::dmx::OutputsPanel::outputsChanged, this, [this](const QList<pxs::dmx::Output> &list) {
            if (m_restoring) return; // an undo puts them back itself
            const QList<pxs::dmx::Output> before = m_outputs;
            m_outputs = list;
            const bool renamed = numbered(m_outputs);
            if (before != m_outputs)
                m_undo.push(new StepEdit(tr("Edit DMX Outputs"), [this, before] { restoreOutputs(before); }, [this, after = m_outputs] { restoreOutputs(after); }));
            m_dev.setDmxOutputs({m_outputs.begin(), m_outputs.end()});
            submit();
            if (renamed) QTimer::singleShot(0, this, [this] { m_panel->setOutputs(m_outputs); });
            if (changed) changed();
        });
        connect(m_grid, &pxs::dmx::ChannelGrid::outputChosen, this, [this](const QVector<int> &channels, int level) {
            auto &lv = m_level[appUniverse()];
            auto &over = m_over[appUniverse()];
            if (lv.isEmpty()) { lv = QByteArray(512, 0); over = QBitArray(512); }
            for (int c : channels) { lv[c - 1] = char(level); over.setBit(c - 1); }
            submit();
            showDmx();
        });
        connect(m_grid, &pxs::dmx::ChannelGrid::releaseRequested, this, [this](const QVector<int> &channels) {
            auto &over = m_over[appUniverse()];
            auto &lv = m_level[appUniverse()];
            for (int c : channels) if (c - 1 < over.size()) { over.clearBit(c - 1); lv[c - 1] = 0; }
            submit();
            showDmx();
        });
        auto *refresh = new QTimer(this);
        connect(refresh, &QTimer::timeout, this, [this] { showDmx(); });
        refresh->start(100);
        // Muted: a line says so over the page, which is let alone
        auto *container = new QWidget;
        auto *cv = new QVBoxLayout(container);
        cv->setContentsMargins(0, 0, 0, 0);
        cv->setSpacing(0);
        m_dmxBanner = new QWidget;
        auto *mbar = new QHBoxLayout(m_dmxBanner);
        mbar->addWidget(new QLabel(tr("DMX is muted: %1").arg(mutedText(Kind::Dmx))), 1);
        auto *unmute = new QPushButton(tr("Unmute"));
        connect(unmute, &QPushButton::clicked, this, [this] { setMuted(Kind::Dmx, false); });
        mbar->addWidget(unmute);
        m_dmxBanner->setVisible(false);
        m_dmxBody = page;
        cv->addWidget(m_dmxBanner);
        cv->addWidget(page, 1);
        return container;
    }
    // The universes of the grid onto the outputs: the levels, and the channels that are ours (an sACN source's per-channel priority)
    void submit()
    {
        if (muted(Kind::Dmx)) return m_sender.follow({}); // no output at all: they are let go
        pxs::dmx::AppUniverses frame, owned;
        for (const auto &[u, over] : m_over) {
            if (over.count(true) == 0) continue;
            QByteArray own(512, 0);
            for (int i = 0; i < 512; ++i) own[i] = over.testBit(i) ? 1 : 0;
            for (const auto &o : m_outputs) { frame[{o.id, u}] = m_level[u]; owned[{o.id, u}] = own; }
        }
        m_sender.follow({m_outputs.begin(), m_outputs.end()});
        m_sender.submit(pxs::dmx::toWire(frame, {m_outputs.begin(), m_outputs.end()}), pxs::dmx::toWire(owned, {m_outputs.begin(), m_outputs.end()}));
    }
    // The universe on screen as the application numbers it (from 1, Art-Net's wire number plus one)
    int appUniverse() const { return m_proto->currentIndex() == 0 ? m_universe->value() + 1 : m_universe->value(); }
    QString netKey() const { return QStringLiteral("%1/%2").arg(m_proto->currentIndex()).arg(m_universe->value()); }
    pxs::dmx::MergeMode mergeMode() const { return m_modes.value(netKey(), 0) == 1 ? pxs::dmx::MergeMode::LTP : pxs::dmx::MergeMode::HTP; }
    void showDmx()
    {
        m_monitor.prune();
        const auto stats = m_monitor.stats();
        // The universes heard, one line each
        QMap<QString, QList<const pxs::dmx::Stream *>> heard;
        for (const auto &st : m_monitor.streams()) heard[QStringLiteral("%1/%2").arg(int(st.frame.sacn)).arg(st.frame.universe)] << &st;
        if (m_autoSelect && m_listen->isChecked()) { // a single live universe is the one to look at
            const pxs::dmx::Stream *only = nullptr;
            int n = 0;
            for (const auto &group : heard)
                for (const auto *st : group) if (m_monitor.live(*st)) { only = st; ++n; break; }
            if (n == 1) {
                m_autoSelect = false;
                const int proto = only->frame.sacn ? 1 : 0;
                { const QSignalBlocker b(m_proto); m_proto->setCurrentIndex(proto); }
                { const QSignalBlocker b(m_universe); m_universe->setRange(proto ? 1 : 0, proto ? 63999 : 32767); m_universe->setValue(only->frame.universe); }
                QString e;
                if (proto) m_monitor.listenTo(only->frame.universe, &e);
            }
        }
        const QString current = netKey();
        {
            const QSignalBlocker b(m_sources);
            m_sources->clear();
            for (auto i = heard.cbegin(); i != heard.cend(); ++i) {
                int live = 0;
                QStringList origins;
                for (const auto *st : i.value()) {
                    if (m_monitor.live(*st)) ++live;
                    origins << st->ip + QStringLiteral(" · ") + st->frame.name;
                }
                const auto &f = i.value().first()->frame;
                auto *item = new QListWidgetItem(QStringLiteral("%1 · U%2  %3  %4 source(s), %5 live · %6")
                                                     .arg(f.sacn ? "sACN" : "Art-Net").arg(f.universe).arg(live ? "●" : "○").arg(i.value().size()).arg(live)
                                                     .arg(m_modes.value(i.key(), 0) ? "LTP" : "HTP"), m_sources);
                item->setData(Qt::UserRole, int(f.sacn));
                item->setData(Qt::UserRole + 1, f.universe);
                item->setToolTip(origins.join('\n'));
                if (i.key() == current) item->setSelected(true);
            }
        }
        { const QSignalBlocker b(m_mode); m_mode->setCurrentIndex(m_modes.value(current, 0)); }
        const bool sacn = m_proto->currentIndex() == 1;
        const int u = appUniverse();
        bool live = false;
        const QByteArray received = m_monitor.merged(sacn, m_universe->value(), mergeMode(), false, &live);
        pxs::dmx::ChannelGrid::State state;
        if (!received.isEmpty()) m_held[current] = received;
        state.received = received.isEmpty() ? m_held.value(current) : received;
        const QByteArray others = m_monitor.merged(sacn, m_universe->value(), mergeMode(), true);
        state.others = others.size() == 512 ? others : QByteArray();
        state.output = m_level.count(u) ? m_level[u] : QByteArray();
        state.overridden = m_over.count(u) ? m_over[u] : QBitArray(512);
        state.following = true;
        m_grid->setState(state);
        live = live && m_listen->isChecked();
        const bool has = state.received.size() == 512;
        m_signal->setText(live ? tr("● Live input") : has ? tr("○ Stale input") : tr("○ No signal"));
        QString hint = m_error;
        if (hint.isEmpty() && m_listen->isChecked()) {
            if (!stats.datagrams) hint = tr("No UDP packets. For local Art-Net choose 127.0.0.1, and check the sender's destination.");
            else if (!stats.received && stats.otherInterface) hint = tr("Traffic arrived on another interface: choose the sender's adapter.");
            else if (!stats.received) hint = tr("UDP traffic, but no DMX packets.");
            else if (!has) hint = tr("DMX sources heard: click a universe above to look at it.");
        }
        m_diag->setText(tr("UDP %1 · DMX %2 · other interface %3 · unsupported %4 · sequence drops %5 · active channels %6\n%7")
                            .arg(stats.datagrams).arg(stats.received).arg(stats.otherInterface).arg(stats.invalid).arg(stats.reordered).arg(m_grid->activeCount()).arg(hint));
    }

    dev::Devices &m_dev;
    QUndoStack m_undo;
    bool m_editing = false, m_restoring = false;
    QJsonObject m_timelineKnown;
    bool m_dmxTouched = false;
    OscListener m_oscIn;
    QCheckBox *m_oscOn = nullptr;
    QSpinBox *m_oscPort = nullptr;
    QLabel *m_oscStatus = nullptr;
    Timecodes m_timecodes;
    Timeline *m_timeline = nullptr;
    pxs::dmx::Sender &m_sender;
    pxs::dmx::Monitor m_monitor;
    MidiMonitor m_midiIn;
    IconRail *m_rail = nullptr;
    std::set<Kind> m_muted;
    QWidget *m_dmxBody = nullptr, *m_dmxBanner = nullptr;
    QStackedWidget *m_stack = nullptr;
    std::map<Kind, Page> m_pages;
    QList<pxs::dmx::Output> m_outputs;
    pxs::dmx::OutputsPanel *m_panel = nullptr;
    pxs::dmx::ChannelGrid *m_grid = nullptr;
    QSpinBox *m_universe = nullptr;
    std::function<void()> m_restart;
    QComboBox *m_iface = nullptr, *m_proto = nullptr, *m_mode = nullptr;
    QCheckBox *m_listen = nullptr, *m_activeOnly = nullptr;
    QLabel *m_signal = nullptr, *m_diag = nullptr;
    QListWidget *m_sources = nullptr;
    QString m_error;
    bool m_autoSelect = true;
    QMap<QString, int> m_modes;
    QMap<QString, QByteArray> m_held;
    std::map<int, QByteArray> m_level;
    std::map<int, QBitArray> m_over;
};
