// Synop's window: the pages together, what is kept in its file, the timeline and what the Log hears. The device manager has its own test
// (devicemanager_test.cpp). Offscreen: QT_QPA_PLATFORM=offscreen.
#include "SynopWindow.h"
#include <pxs/devicemanager/AudioGen.h>

#include <Interactions.h>
#include <OscCodec.h>

#include <QComboBox>
#include <QElapsedTimer>
#include <QListWidget>
#include <QPushButton>
#include <QUdpSocket>
#include <QWindow>
#include <cstdio>
#include <cstdlib>

static int failures = 0;
#define CHECK(cond)                                                                                            \
    do {                                                                                                       \
        if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; }       \
    } while (0)

static void pump(int ms, const std::function<bool()> &until = [] { return false; })
{
    QElapsedTimer waited;
    waited.start();
    while (!until() && waited.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("SynopTest"));
    pxs::devices::Devices devices(QStringLiteral("SynopTest"));
    pxs::dmx::Sender sender;
    SynopWindow window(devices, sender);
    window.resize(1100, 700);
    window.show();
    using pxs::devices::Kind;
    pxs::devicemanager::Manager &manager = window.manager();
    QUndoStack &undo = window.context().history.stack();
    CHECK(manager.pageCount() == 8 && manager.rail().count() == 8);

    const auto clickShown = [&](const QString &text) {
        QPushButton *found = nullptr;
        for (auto *b : window.findChildren<QPushButton *>())
            if (b->text() == text && b->isVisible()) found = b;
        CHECK(found);
        if (found) found->click();
        QCoreApplication::processEvents();
    };

    // A device of each kind made by +, one step each
    for (const auto &[row, kind] : {std::pair<int, Kind>{0, Kind::Osc}, {2, Kind::Midi}, {4, Kind::Timecode}}) {
        manager.showPage(row);
        QCoreApplication::processEvents();
        const int steps = undo.index();
        clickShown(QStringLiteral("+"));
        int n = 0;
        for (const auto *d : devices.all()) n += d->kind == kind;
        CHECK(n == 1 && undo.index() == steps + 1);
    }

    // The two DMX inputs: always there, kept with the project, and an edit is a step
    {
        undo.clear();
        auto in = window.dmx().inputs();
        CHECK(in.size() == 2 && !in[0].sacn && in[1].sacn && in[0].enabled && in[1].enabled);
        CHECK((in[1].universeSet() == QSet<int>{1}));
        in[1].universes = QStringLiteral("2-4, 9, x");
        in[1].mode = pxs::dmx::MergeMode::LTP;
        in[1].enabled = false;
        window.dmx().setInputs(in);
        CHECK(!undo.canUndo()); // loaded: no step
        CHECK((window.dmx().inputs()[1].universeSet() == QSet<int>{2, 3, 4, 9}));
        const QJsonObject saved = window.toJson();
        CHECK(saved.value("dmx_inputs").toArray().size() == 2);
        window.dmx().setInputs({in[0], in[0]}); // a second Art-Net one is made the sACN one: still two, in that order
        CHECK(window.dmx().inputs()[1].sacn);
        window.fromJson(saved);
        CHECK(window.dmx().inputs()[1].mode == pxs::dmx::MergeMode::LTP && !window.dmx().inputs()[1].enabled);
    }

    // The DMX outputs and the timeline are steps too; what is loaded is not
    {
        undo.clear();
        manager.showPage(3);
        QCoreApplication::processEvents();
        clickShown(QStringLiteral("+")); // as every page of the manager
        CHECK(window.dmx().outputs().size() == 1 && undo.canUndo());
        undo.undo();
        CHECK(window.dmx().outputs().size() == 0);
        undo.redo();
        CHECK(window.dmx().outputs().size() == 1);
        manager.showPage(6);
        QCoreApplication::processEvents();
        CHECK(window.timelines().count() == 0);
        clickShown(QStringLiteral("+")); // a timeline, as a device is made on the other pages
        CHECK(window.timelines().count() == 1 && window.timeline().trackCount() == 0);
        undo.undo();
        CHECK(window.timelines().count() == 0);
        undo.redo();
        CHECK(window.timelines().count() == 1);
        clickShown(QStringLiteral("+ Track"));
        CHECK(window.timeline().trackCount() == 1);
        // It aims at a device, not at a port
        CHECK(devices.find(window.timeline().animation().tracks.front().layer) != nullptr);
        undo.undo();
        CHECK(window.timeline().trackCount() == 0);
        undo.redo();
        CHECK(window.timeline().trackCount() == 1);
    }

    // Everything made by hand is in the file, and comes back from it
    {
        const QJsonObject saved = window.toJson();
        pxs::devices::Devices otherDevices(QStringLiteral("SynopTest"));
        pxs::dmx::Sender otherSender;
        SynopWindow other(otherDevices, otherSender);
        other.fromJson(saved);
        CHECK(other.toJson() == saved);
        CHECK(!other.context().history.stack().canUndo());
    }

    // A project saved when there was one timeline, under "timeline", opens with it; and many keep their order
    {
        pxs::devices::Devices otherDevices(QStringLiteral("SynopTest"));
        pxs::dmx::Sender otherSender;
        SynopWindow other(otherDevices, otherSender);
        const QString kept = window.timeline().name();
        other.fromJson(QJsonObject{{"timeline", window.timeline().toJson()}});
        CHECK(other.timelines().count() == 1 && other.timelines().at(0)->name() == kept && other.timelines().at(0)->trackCount() == window.timeline().trackCount());
        other.timelines().addOne();
        CHECK(other.timelines().count() == 2 && other.timelines().at(1)->name() != kept);
        const QJsonObject two = other.toJson();
        SynopWindow again(otherDevices, otherSender);
        again.fromJson(two);
        CHECK(again.timelines().count() == 2 && again.toJson() == two);
    }

    // A device the timeline aims at is removed: it is still named, also after a reload, and its tracks go to another one in one step
    {
        const quint64 gone = window.timeline().animation().tracks.front().layer;
        const QString name = devices.nameOf(gone);
        const Kind kind = devices.find(gone)->kind;
        window.context().history.edit(QStringLiteral("Remove"), [&] { pxs::devicemanager::ports::removeDevice(devices, gone); });
        const auto bar = [](SynopWindow &w) { return w.findChild<QWidget *>(QStringLiteral("relinkBar")); };
        CHECK(!bar(window)->isHidden());
        CHECK(bar(window)->findChild<QLabel *>()->text().contains(name));
        const auto says = [&](const QString &text) {
            pump(50);
            for (auto *combo : window.timeline().findChildren<QComboBox *>())
                if (!combo->isHidden() && combo->currentText().contains(text)) return true;
            return false;
        };
        CHECK(says(name + QStringLiteral(" (gone)"))); // the track itself says it too

        pxs::devices::Devices otherDevices(QStringLiteral("SynopTest"));
        pxs::dmx::Sender otherSender;
        SynopWindow other(otherDevices, otherSender);
        other.fromJson(window.toJson());
        CHECK(!bar(other)->isHidden() && bar(other)->findChild<QLabel *>()->text().contains(name));

        quint64 next = 0;
        window.context().history.edit(QStringLiteral("Add"), [&] {
            auto device = pxs::core::device::defaultDevice(kind);
            device->name = "Replacement";
            next = devices.add(*device);
        });
        const int steps = undo.index();
        window.timeline().relink(gone, next);
        CHECK(window.timeline().animation().tracks.front().layer == next);
        CHECK(bar(window)->isHidden() && undo.index() == steps + 1);
        undo.undo();
        CHECK(window.timeline().animation().tracks.front().layer == gone && !bar(window)->isHidden());
        undo.redo();
        CHECK(bar(window)->isHidden());
    }

    // The timeline plays a DMX track: a ramp over 0.2 s ends at 255 on its channel, which is let go when it stops
    {
        Timeline tl(window.context());
        std::map<std::pair<int, int>, int> sent;
        std::vector<std::pair<int, int>> released;
        tl.dmx = [&](int u, int c, int v) { sent[{u, c}] = v; };
        tl.dmxRelease = [&](int u, int c) { released.push_back({u, c}); };
        const QJsonObject track{{"holder", 0}, {"path", QStringLiteral("dmx/2/5")}, {"name", QStringLiteral("ramp")},
                                {"keys", QJsonArray{QJsonArray{0.0, 0.0}, QJsonArray{0.2, 255.0}}}};
        tl.fromJson(QJsonObject{{"timeline", QJsonObject{{"id", 1}, {"name", QStringLiteral("t")}, {"duration", 0.2}, {"loop", QStringLiteral("once")}, {"tracks", QJsonArray{track}}}}});
        CHECK(tl.trackCount() == 1);
        tl.transport(AnimAction::Play);
        pump(600);
        CHECK((sent.count({2, 5}) && sent[{2, 5}] == 255));
        CHECK((!released.empty() && released.front() == std::make_pair(2, 5)));
        const QJsonObject saved = tl.toJson();
        Timeline other(window.context());
        other.fromJson(saved);
        CHECK(other.toJson() == saved);
        CHECK(tl.animation().tracks[0].param == QLatin1String("dmx/2/5"));
    }
    // A track's filters are run on what it sends: the ramp through a remap that turns 0..255 over ends at 0, not at 255
    {
        Timeline tl(window.context());
        std::map<std::pair<int, int>, int> sent;
        tl.dmx = [&](int u, int c, int v) { sent[{u, c}] = v; };
        const QJsonObject track{{"holder", 0}, {"path", QStringLiteral("dmx/2/6")}, {"name", QStringLiteral("inverted")},
                                {"keys", QJsonArray{QJsonArray{0.0, 0.0}, QJsonArray{0.2, 255.0}}},
                                {"filters", Interaction::filtersToJson({InteractionStage::remap(0, 255, 255, 0)})}};
        tl.fromJson(QJsonObject{{"timeline", QJsonObject{{"id", 1}, {"name", QStringLiteral("t")}, {"duration", 0.2}, {"loop", QStringLiteral("once")}, {"tracks", QJsonArray{track}}}}});
        CHECK(!tl.animation().tracks.empty() && tl.animation().tracks[0].filters.size() == 1);
        tl.transport(AnimAction::Play);
        pump(600);
        CHECK((sent.count({2, 6}) && sent[{2, 6}] == 0));
        CHECK(tl.toJson().value("timeline").toObject().value("tracks").toArray().at(0).toObject().contains("filters"));
    }
    // What the grid and a timeline hold on DMX are two layers
    {
        window.dmx().play(1, 3, 200);
        window.dmx().flush();
        CHECK(window.dmx().level(1, 3) == 200);
        window.dmx().release(1, 3);
        window.dmx().flush();
        CHECK(window.dmx().level(1, 3) == -1);
    }

    // A key is one line of the Log, however many widgets it goes through
    {
        manager.showPage(0);
        QCoreApplication::processEvents();
        EventLog::instance().clear();
        QKeyEvent press(QEvent::KeyPress, Qt::Key_F7, Qt::NoModifier);
        QApplication::sendEvent(window.windowHandle(), &press);
        int lines = 0;
        for (const auto &e : EventLog::instance().entries()) lines += e.channel == EventLog::Keyboard;
        CHECK(lines == 1);
    }

    // OSC that arrives is lines of the Log: its sender, its address, its typed arguments; a packet that is not OSC is one too
    {
        OscListener in;
        CHECK(in.listen(0));
        CHECK(in.listening() && in.port() != 0);
        EventLog::instance().clear();
        QUdpSocket out;
        osc::Message m;
        m.address = QStringLiteral("/synop/test");
        m.types = QStringLiteral("ifsT");
        m.args = {7, 0.5f, QStringLiteral("hi"), true};
        out.writeDatagram(osc::encode(m), QHostAddress::LocalHost, in.port());
        out.writeDatagram(QByteArray("not osc at all"), QHostAddress::LocalHost, in.port());
        pump(2000, [&] { return in.received() >= 2; });
        CHECK(in.received() == 2);
        bool message = false, bad = false;
        for (const auto &e : EventLog::instance().entries()) {
            if (e.channel != EventLog::OscIn) continue;
            message = message || (e.message.contains(QLatin1String("/synop/test = i:7 f:0.5 s:\"hi\" T")) && e.message.startsWith(QLatin1String("127.0.0.1:")));
            bad = bad || e.message.contains(QLatin1String("not OSC"));
        }
        CHECK(message && bad);
        in.setActive(false); // muted: the port is let go
        CHECK(!in.listening());
        in.stop();
    }
    // Muting OSC lets the Log's own port go
    {
        window.oscInput().enable(0);
        CHECK(window.oscInput().listening());
        window.context().router.setMuted(Kind::Osc, true);
        CHECK(!window.oscInput().listening());
        window.context().router.setMuted(Kind::Osc, false);
        CHECK(window.oscInput().listening());
        window.oscInput().stop();
    }

    // The test signals: levels, the tone's pitch, the beep's gaps, the channels asked
    {
        using namespace pxs::devicemanager::audiogen;
        Source src(48000);
        src.gain = 1;
        const auto rms = [&](Signal sig, int n) {
            src.signal = sig;
            double sum = 0, top = 0;
            for (int i = 0; i < n; ++i) { const double x = src.next(); sum += x * x; top = std::max(top, std::fabs(x)); }
            CHECK(top <= 1.0);
            return std::sqrt(sum / n);
        };
        CHECK(rms(Signal::White, 48000) > 0.4 && rms(Signal::White, 48000) < 0.7); // uniform -1..1: 0.577
        CHECK(rms(Signal::Pink, 48000) > 0.02);
        CHECK(std::fabs(rms(Signal::Tone, 48000) - 0.7071) < 0.01);
        src.signal = Signal::Tone;
        src.frequency = 1000;
        int crossings = 0;
        float last = 0;
        for (int i = 0; i < 48000; ++i) { const float x = src.next(); if (last <= 0 && x > 0) ++crossings; last = x; }
        CHECK(crossings >= 999 && crossings <= 1001); // 1000 Hz
        Source beep(48000);
        beep.signal = Signal::Beep;
        beep.gain = 1;
        double on = 0, off = 0;
        for (int i = 0; i < 48000; ++i) { const double x = std::fabs(beep.next()); (i < 9600 ? on : off) += x; }
        CHECK(on > 1000 && off == 0); // 200 ms of sound, then silence
        Stream st(48000, 2);
        st.source.signal = Signal::Tone;
        st.source.gain = 0.5;
        st.channels = Channels::Left;
        int16_t buf[2 * 64];
        st.read(reinterpret_cast<char *>(buf), sizeof buf);
        bool right = false, left = false;
        for (int i = 0; i < 64; ++i) { left = left || buf[2 * i] != 0; right = right || buf[2 * i + 1] != 0; }
        CHECK(left && !right);
        Player p;
        p.configure(Signal::Tone, 100000, 10, Channels::Both); // no stream yet: nothing, and no crash
        CHECK(!p.playing());
    }

    std::printf(failures ? "%d failure(s)\n" : "manager: ok\n", failures);
    return failures ? 1 : 0;
}
