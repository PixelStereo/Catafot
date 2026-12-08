// The Device Manager, driven as a person does: the + and − of each list, then undo and redo. Offscreen: QT_QPA_PLATFORM=offscreen.
#include "Manager.h"

#include <cstdio>
#include <cstdlib>

static int failures = 0;
#define CHECK(cond)                                                                                            \
    do {                                                                                                       \
        if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; }       \
    } while (0)

static QPushButton *button(QWidget *page, const QString &text)
{
    for (auto *b : page->findChildren<QPushButton *>())
        if (b->text() == text && b->isVisible()) return b;
    return nullptr;
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("SynopTest"));
    pxs::devices::Devices devices(QStringLiteral("SynopTest"));
    pxs::dmx::Sender sender;
    Manager manager(devices, sender);
    manager.show();

    IconRail *rail = &manager.rail();
    CHECK(rail->count() == 8);
    manager.showPage(0); // OSC
    QPushButton *add = button(&manager, QStringLiteral("+"));
    QPushButton *remove = button(&manager, QStringLiteral("−"));
    CHECK(add && remove);
    if (!add || !remove) return 1;

    const auto count = [&](pxs::devices::Kind kind) {
        int n = 0;
        for (const auto *d : devices.all()) n += d->kind == kind;
        return n;
    };
    QUndoStack &undo = manager.undoStack();
    CHECK(count(pxs::devices::Kind::Osc) == 0);
    CHECK(!undo.canUndo());

    add->click();
    CHECK(count(pxs::devices::Kind::Osc) == 1);
    CHECK(undo.count() == 1);
    // A device and its port are made together: one port too
    const int ports = int(devices.endpoints().size());
    CHECK(ports >= 1);

    undo.undo();
    CHECK(count(pxs::devices::Kind::Osc) == 0);
    CHECK(int(devices.endpoints().size()) == ports - 1); // the port goes with the device
    undo.redo();
    CHECK(count(pxs::devices::Kind::Osc) == 1);
    CHECK(int(devices.endpoints().size()) == ports);

    // Removing is one step as well, and comes back
    const auto shownList = [&] {
        for (auto *l : manager.findChildren<QListWidget *>()) if (l->isVisible()) return l;
        return static_cast<QListWidget *>(nullptr);
    };
    QListWidget *list = shownList();
    CHECK(list);
    CHECK(list->count() == 1);
    list->setCurrentRow(0);
    remove->click();
    CHECK(count(pxs::devices::Kind::Osc) == 0);
    CHECK(int(devices.endpoints().size()) == ports - 1);
    undo.undo();
    CHECK(count(pxs::devices::Kind::Osc) == 1);
    CHECK(int(devices.endpoints().size()) == ports);

    // A rename is a step, with its port named alike
    list->setCurrentRow(0);
    QCoreApplication::processEvents(); // the page of the row, made again after the undo
    QCoreApplication::processEvents(); // and shown
    QLineEdit *name = nullptr;
    for (auto *e : manager.findChildren<QLineEdit *>()) if (e->isVisible() && e->text() == q(devices.all().front()->name)) name = e;
    CHECK(name);
    if (name) {
        const int steps = undo.index();
        name->setText(QStringLiteral("Desk"));
        name->editingFinished();
        CHECK(undo.index() == steps + 1); // the device and its port: one step
        CHECK(q(devices.all().front()->name) == QStringLiteral("Desk"));
        undo.undo();
        CHECK(q(devices.all().front()->name) != QStringLiteral("Desk"));
    }

    // Each kind makes what it should
    const struct { int row; pxs::devices::Kind kind; } kinds[] = {{2, pxs::devices::Kind::Midi}, {4, pxs::devices::Kind::Timecode}};
    for (const auto &k : kinds) {
        manager.showPage(k.row);
        QPushButton *plus = nullptr;
        for (auto *b : manager.findChildren<QPushButton *>()) if (b->text() == QStringLiteral("+") && b->isVisible()) plus = b;
        CHECK(plus);
        if (!plus) continue;
        plus->click();
        CHECK(count(k.kind) == 1);
        undo.undo();
        CHECK(count(k.kind) == 0);
    }
    // The settings of a timecode made here are a step too, and the clock keeps running through an undo
    manager.showPage(4);
    QPushButton *plusTc = nullptr; // found first: a click makes the page again, and the buttons found with it are gone
    for (auto *b : manager.findChildren<QPushButton *>()) if (b->text() == QStringLiteral("+") && b->isVisible()) plusTc = b;
    CHECK(plusTc);
    if (plusTc) plusTc->click();
    CHECK(count(pxs::devices::Kind::Timecode) == 1);
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    const quint64 tc = devices.all().front()->kind == pxs::devices::Kind::Timecode ? devices.all().front()->id : 0;
    QComboBox *rate = nullptr;
    for (auto *c : manager.findChildren<QComboBox *>()) if (c->isVisible() && c->findText(Timecode::rateName(TcRate::Fps2997Df)) >= 0) rate = c;
    CHECK(rate);
    if (rate && tc) {
        const TcRate was = manager.timecodes().settings(tc).rate;
        rate->setCurrentIndex(int(TcRate::Fps2997Df));
        rate->activated(int(TcRate::Fps2997Df));
        CHECK(manager.timecodes().settings(tc).rate == TcRate::Fps2997Df);
        undo.undo();
        CHECK(manager.timecodes().settings(tc).rate == was);
        undo.redo();
        CHECK(manager.timecodes().settings(tc).rate == TcRate::Fps2997Df);
    }
    // A timecode made here is there: its dot is full, as for any device that is up
    {
        manager.showPage(4);
        QCoreApplication::processEvents();
        QListWidget *tcList = nullptr;
        for (auto *l : manager.findChildren<QListWidget *>()) if (l->isVisible()) tcList = l;
        CHECK(tcList && tcList->count() == 1);
        if (tcList && tcList->count() == 1) {
            CHECK(tcList->item(0)->data(rows::Online).toBool());
            CHECK(tcList->item(0)->data(rows::Subtitle).toString().contains(QStringLiteral("generator"))); // says where it comes from
        }
    }

    // The audio page says what each device of the machine is, and listens only to what has an input
    {
        devices.setAudioLister([](bool inputs) { return inputs ? QStringList{QStringLiteral("Mic"), QStringLiteral("Both")} : QStringList{QStringLiteral("Both"), QStringLiteral("Spk")}; });
        manager.showPage(5);
        QPushButton *plusAudio = nullptr;
        for (auto *b : manager.findChildren<QPushButton *>()) if (b->text() == QStringLiteral("+") && b->isVisible()) plusAudio = b;
        CHECK(plusAudio);
        if (plusAudio) plusAudio->click();
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        quint64 audioId = 0;
        for (const auto *e : devices.endpoints()) if (e->kind == pxs::devices::Kind::Audio) audioId = e->id;
        CHECK(audioId);
        const auto deviceCombo = [&]() -> QComboBox * {
            for (auto *c : manager.findChildren<QComboBox *>()) if (c->isVisible() && c->findData(QStringLiteral("@default")) >= 0) return c;
            return nullptr;
        };
        const auto taps = [&] { int n = 0; for (auto *o : manager.findChildren<QObject *>()) n += dynamic_cast<AudioTap *>(o) != nullptr; return n; }; // AudioTap has no Q_OBJECT
        QComboBox *combo = deviceCombo();
        CHECK(combo);
        if (combo) {
            QStringList labels;
            for (int i = 0; i < combo->count(); ++i) labels << combo->itemText(i);
            CHECK(labels.contains(QStringLiteral("Mic (in)")));
            CHECK(labels.contains(QStringLiteral("Spk (out)")));
            CHECK(labels.contains(QStringLiteral("Both (in/out)")));
            CHECK(taps() == 1); // the system's default input
            // An output only is what the endpoint holds: shown as such, and not listened to
            combo->setCurrentIndex(combo->findData(QStringLiteral("Spk")));
            combo->activated(combo->currentIndex());
            QCoreApplication::processEvents();
            QCoreApplication::processEvents();
            CHECK(std::string(devices.endpoint(audioId)->audioDevice) == "Spk");
            combo = deviceCombo();
            CHECK(combo && combo->currentText() == QStringLiteral("Spk (out)"));
            CHECK(taps() == 0);
        }
    }
    // What is removed leaves its properties with it, on every list, and from the page of a clock that listed its port
    {
        using pxs::devices::Kind;
        const auto settle = [] { QCoreApplication::processEvents(); QCoreApplication::processEvents(); };
        const auto shownButton = [&](const QString &text) {
            QPushButton *found = nullptr;
            for (auto *b : manager.findChildren<QPushButton *>()) if (b->text() == text && b->isVisible()) found = b;
            return found;
        };
        const auto fields = [&] { int n = 0; for (auto *e : manager.findChildren<QLineEdit *>()) n += e->isVisible(); return n; };
        for (const int row : {0, 2, 4, 5}) { // OSC, MIDI, Timecode, Audio
            manager.showPage(row);
            settle();
            QListWidget *l = shownList();
            CHECK(l);
            if (!l) continue;
            if (!l->count()) { shownButton(QStringLiteral("+"))->click(); settle(); l = shownList(); }
            while (l->count()) {
                l->setCurrentRow(0);
                settle();
                CHECK(fields() > 0);
                shownButton(QStringLiteral("−"))->click();
                settle();
                if (!l->currentItem()) CHECK(fields() == 0);
            }
            CHECK(fields() == 0);
        }
        // A clock shown: the MIDI port it could send to goes, and its line goes with it
        const auto mtc = [&] {
            for (auto *b : manager.findChildren<QCheckBox *>()) if (b->isVisible() && b->text().startsWith(QStringLiteral("MTC · "))) return true;
            return false;
        };
        manager.showPage(2);
        shownButton(QStringLiteral("+"))->click();
        settle();
        manager.showPage(4);
        shownButton(QStringLiteral("+"))->click();
        settle();
        CHECK(mtc());
        manager.showPage(2);
        shownList()->setCurrentRow(0);
        shownButton(QStringLiteral("−"))->click();
        settle();
        manager.showPage(4);
        settle();
        CHECK(!mtc());
    }
    // The DMX outputs and the timeline are steps too; what is loaded is not
    {
        undo.clear();
        manager.setOutputs({});
        manager.loadTimeline(QJsonObject());
        CHECK(!undo.canUndo());
        const auto clickShown = [&](const QString &text) {
            QPushButton *found = nullptr;
            for (auto *b : manager.findChildren<QPushButton *>()) if (b->text() == text && b->isVisible()) found = b;
            CHECK(found);
            if (found) found->click();
        };
        manager.showPage(3);
        QCoreApplication::processEvents();
        clickShown(QStringLiteral("+ Output"));
        CHECK(manager.outputs().size() == 1);
        CHECK(undo.canUndo());
        undo.undo();
        CHECK(manager.outputs().size() == 0);
        undo.redo();
        CHECK(manager.outputs().size() == 1);
        const int steps = undo.count();
        manager.setOutputs({}); // loaded from the file: not a step
        CHECK(manager.outputs().size() == 0 && undo.count() == steps);

        manager.showPage(6);
        QCoreApplication::processEvents();
        const auto events = [&] { return manager.timeline().toJson().value("timeline").toObject().value("tracks").toArray().size(); };
        CHECK(events() == 0);
        clickShown(QStringLiteral("+ Track"));
        CHECK(events() == 1);
        undo.undo();
        CHECK(events() == 0);
        undo.redo();
        CHECK(events() == 1);
    }
    // The timeline plays a DMX track: a ramp over 0.2 s ends at 255 on its channel, which is let go when it stops
    {
        Timeline tl(devices);
        std::map<std::pair<int, int>, int> sent;
        std::vector<std::pair<int, int>> released;
        tl.dmx = [&](int u, int c, int v) { sent[{u, c}] = v; };
        tl.dmxRelease = [&](int u, int c) { released.push_back({u, c}); };
        const QJsonObject track{{"holder", 0}, {"path", QStringLiteral("dmx/2/5")}, {"name", QStringLiteral("ramp")},
                                {"keys", QJsonArray{QJsonArray{0.0, 0.0}, QJsonArray{0.2, 255.0}}}};
        tl.fromJson(QJsonObject{{"timeline", QJsonObject{{"id", 1}, {"name", QStringLiteral("t")}, {"duration", 0.2}, {"loop", QStringLiteral("once")}, {"tracks", QJsonArray{track}}}}});
        CHECK(tl.trackCount() == 1);
        tl.transport(AnimAction::Play);
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < 600) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        CHECK((sent.count({2, 5}) && sent[{2, 5}] == 255));
        CHECK((!released.empty() && released.front() == std::make_pair(2, 5)));
        // Saved and loaded again as it was
        const QJsonObject saved = tl.toJson();
        Timeline other(devices);
        other.fromJson(saved);
        CHECK(other.toJson() == saved);
        CHECK(tl.animation().tracks[0].param == QLatin1String("dmx/2/5"));
    }

    // OSC that arrives is lines of the Log: its sender, its address, its typed arguments; a packet that is not OSC is one too
    {
        OscListener in;
        CHECK(in.listen(0));
        CHECK(in.listening() && in.port() != 0);
        EventLog::instance().clear();
        QUdpSocket out;
        QString error;
        out.writeDatagram(oscPacket(QStringLiteral("/synop/test i:7 f:0.5 s:hi T"), 0, nullptr, &error), QHostAddress::LocalHost, in.port());
        out.writeDatagram(QByteArray("not osc at all"), QHostAddress::LocalHost, in.port());
        QElapsedTimer waited;
        waited.start();
        while (in.received() < 2 && waited.elapsed() < 2000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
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

    // Alt-click on the rail mutes a protocol, and again unmutes it; what was made is kept
    {
        using pxs::devices::Kind;
        manager.showPage(0);
        const int before = count(Kind::Osc);
        const QPoint at(rail->width() / 2, 8 + 31); // the first entry (OSC)
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), rail->mapToGlobal(QPointF(at)), Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
        QApplication::sendEvent(rail, &press);
        CHECK(manager.muted(Kind::Osc));
        CHECK(rail->off(0));
        CHECK(!manager.muted(Kind::Midi));
        CHECK(count(Kind::Osc) == before);
        QApplication::sendEvent(rail, &press);
        CHECK(!manager.muted(Kind::Osc));
        CHECK(!rail->off(0));
        manager.setMuted(Kind::Midi, true);
        manager.setMuted(Kind::Dmx, true);
        manager.setMuted(Kind::Timecode, true);
        CHECK(manager.muted(Kind::Dmx) && rail->off(3));
        manager.setMuted(Kind::Midi, false);
        manager.setMuted(Kind::Dmx, false);
        manager.setMuted(Kind::Timecode, false);
        CHECK(!manager.muted(Kind::Dmx));
    }

    // The test signals: levels, the tone's pitch, the beep's gaps, the channels asked
    {
        using namespace audiogen;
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
