// The timecode and audio pages of the device manager (the manager itself is tested in pxs-qt). Offscreen. No audio input is ever opened: a machine would ask for the microphone.
#include <pxs/devicemanager/Connections.h>
#include <pxs/devicemanager/Manager.h>
#include "MediaPages.h"
#include <pxs/devicemanager/OscQueryView.h>
#include <pxs/devicemanager/Pages.h>
#include <pxs/devicemanager/RailIcons.h>

#include <ColorPicker.h>
#include <QScrollBar>
#include <QTreeWidget>
#include <QWheelEvent>
#include <Fields.h>
#include <OscCodec.h>
#include <pxs/OscService.h>
#include <pxs/core/tree/oscquery.h>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QNetworkDatagram>
#include <QPushButton>
#include <QSpinBox>
#include <QLabel>
#include <QToolButton>
#include <QUdpSocket>
#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                                                            \
    do {                                                                                                       \
        if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; }       \
    } while (0)

using namespace pxs::devicemanager;

static void pump(const std::function<bool()> &until, int ms = 8000)
{
    QElapsedTimer t;
    t.start();
    while (!until() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}
static void settle()
{
    for (int i = 0; i < 3; ++i) {
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
}
static int countOf(const dev::Devices &devices, Kind kind)
{
    int n = 0;
    for (const auto *d : devices.all()) n += d->kind == kind;
    return n;
}
static int portsOf(const dev::Devices &devices, Kind kind)
{
    int n = 0;
    for (const auto *e : devices.endpoints()) n += e->kind == kind;
    return n;
}
static bool everyPatchHasItsPort(const dev::Devices &devices)
{
    for (const auto *d : devices.all())
        for (const auto &p : d->patches)
            if (!devices.endpoint(p.endpoint)) return false;
    return true;
}
static std::vector<Patch> outs(const dev::Devices &devices, quint64 id, Direction direction = Direction::Out)
{
    std::vector<Patch> out;
    if (const auto *d = devices.find(id))
        for (const auto &p : d->patches)
            if (p.direction == direction) out.push_back(p);
    return out;
}

// Muting stops what is sent, not only what the screen says; and a removed clock leaves nothing for the next one
static void timecodes()
{
    dev::Devices devices(QStringLiteral("DmTest"));
    Context context(devices, QStringLiteral("DmTest"));
    Timecodes clocks(context);
    TimecodePage page(context, clocks);
    page.show();
    page.add();
    const quint64 id = page.current();
    CHECK(id && clocks.online(id));
    auto settings = clocks.settings(id);
    settings.run = true;
    settings.start = QStringLiteral("10:00:00:00");
    context.history.edit(QStringLiteral("Edit"), [&] { clocks.setSettings(id, settings); });

    page.setOutput(id, ports::virtualMidi(QStringLiteral("DmTest Midi")), true);
    page.setOutput(id, ports::audio(QStringLiteral("No such output")), true, 2);
    CHECK(clocks.midiRoutes() == 1 && clocks.audioRoutes() == 1);
    // One line for each kind of timecode: the outputs it is sent to summed up on its button
    page.select(id);
    pump([] { return false; }, 120); // the lines follow what is connected on the page's beat
    {
        auto *mtc = page.findChild<QPushButton *>(QStringLiteral("outputsMtc"));
        auto *ltc = page.findChild<QPushButton *>(QStringLiteral("outputsLtc"));
        CHECK(mtc && ltc);
        if (mtc && ltc) {
            CHECK(mtc->text().contains(QStringLiteral("DmTest Midi")) && ltc->text().contains(QStringLiteral("No such output")));
            // Opened, the outputs are switched on and off in place, and the popup stays while they are
            ltc->click();
            QWidget *popup = nullptr;
            for (QWidget *w : QApplication::topLevelWidgets())
                if (w->objectName() == QStringLiteral("outputsPopup") && w->isVisible()) popup = w;
            CHECK(popup);
            if (popup) {
                QCheckBox *box = nullptr;
                for (QCheckBox *b : popup->findChildren<QCheckBox *>(QStringLiteral("outputBox")))
                    if (b->text().contains(QStringLiteral("No such output"))) box = b;
                CHECK(box && box->isChecked());
                if (!box) return;
                box->setChecked(false);
                pump([] { return false; }, 120);
                CHECK(clocks.audioRoutes() == 0 && popup->isVisible() && ltc->text().startsWith(QStringLiteral("Off")));
                box->setChecked(true);
                pump([] { return false; }, 120);
                CHECK(clocks.audioRoutes() == 1 && popup->isVisible());
                popup->close();
            }
        }
    }
    context.router.setMuted(Kind::Midi, true);
    CHECK(clocks.midiRoutes() == 0 && clocks.audioRoutes() == 1);
    context.router.setMuted(Kind::Audio, true);
    CHECK(clocks.audioRoutes() == 0);
    context.router.setMuted(Kind::Midi, false);
    context.router.setMuted(Kind::Audio, false);
    CHECK(clocks.midiRoutes() == 1);
    context.router.setMuted(Kind::Timecode, true);
    CHECK(!clocks.online(id) && clocks.midiRoutes() == 0 && clocks.audioRoutes() == 0);
    context.router.setMuted(Kind::Timecode, false);

    // An input that is not there is not replaced by the default one
    page.setSource(id, ports::audio(QStringLiteral("No such input")));
    CHECK(!clocks.online(id));
    CHECK(clocks.listening(id).contains(QStringLiteral("not there")));
    page.setSource(id, std::nullopt);
    CHECK(clocks.online(id));
    CHECK(portsOf(devices, Kind::Audio) == 1); // trying an input leaves no row behind on the Audio page

    // Removed: undone, it comes back with its settings and ports; removed for good, nothing is kept, even through a save
    page.select(id);
    page.removeCurrent();
    CHECK(portsOf(devices, Kind::Midi) == 0 && portsOf(devices, Kind::Audio) == 0); // the audio port made for the clock goes with it
    CHECK(clocks.toJson().isEmpty());
    context.history.stack().undo();
    CHECK(clocks.settings(id).start == QStringLiteral("10:00:00:00") && outs(devices, id).size() == 2);
    context.history.stack().redo();
    page.add();
    const quint64 again = page.current();
    CHECK(clocks.settings(again).start == QStringLiteral("01:00:00:00") && !clocks.settings(again).run);

    // What is saved is found again by a new one, loaded before the devices
    auto kept = clocks.settings(again);
    kept.start = QStringLiteral("02:00:00:00");
    clocks.setSettings(again, kept);
    dev::Devices other(QStringLiteral("DmTest"));
    Context loadedContext(other, QStringLiteral("DmTest"));
    Timecodes loaded(loadedContext);
    loaded.fromJson(clocks.toJson());
    CHECK(other.fromJson(devices.toJson()));
    CHECK(loaded.settings(again).start == QStringLiteral("02:00:00:00") && loaded.text(again) == QStringLiteral("02:00:00:00"));
}

// The audio page: what each device is, and another one chosen keeps what is connected
static void audio()
{
    dev::Devices devices(QStringLiteral("DmTest"));
    devices.setAudioLister([](bool inputs) {
        return inputs ? QStringList{QStringLiteral("Mic"), QStringLiteral("Both")} : QStringList{QStringLiteral("Both"), QStringLiteral("Spk"), QStringLiteral("Spk 2")};
    });
    Context context(devices, QStringLiteral("DmTest"));
    Timecodes clocks(context);
    AudioPage page(context);
    page.show();
    const quint64 port = devices.addEndpoint(ports::audio(QStringLiteral("Spk")));
    page.refresh();
    page.select(port);
    settle();
    auto *combo = page.findChild<QComboBox *>(QStringLiteral("audioDevice"));
    CHECK(combo);
    if (!combo) return;
    QStringList labels;
    for (int i = 0; i < combo->count(); ++i) labels << combo->itemText(i);
    CHECK(labels.contains(QStringLiteral("Mic (in)")) && labels.contains(QStringLiteral("Spk (out)")) && labels.contains(QStringLiteral("Both (in/out)")));

    const quint64 clock = devices.add(Kind::Timecode);
    CHECK(ports::connect(devices, clock, *devices.endpoint(port), Direction::Out));
    settle(); // who uses it is shown: what was chosen from is built again
    combo = page.findChild<QComboBox *>(QStringLiteral("audioDevice"));
    CHECK(combo);
    if (!combo) return;
    combo->setCurrentIndex(combo->findData(QStringLiteral("Spk 2")));
    combo->activated(combo->currentIndex());
    settle();
    CHECK(outs(devices, clock).size() == 1);
    const auto *now = devices.endpoint(outs(devices, clock).front().endpoint);
    CHECK(now && qs(now->audioDevice) == QStringLiteral("Spk 2") && qs(now->name) == QStringLiteral("Spk 2"));
    CHECK(portsOf(devices, Kind::Audio) == 1);

    // In use: it says by whom and is not removed from under them; its device pulled out, it is named as not here
    const quint64 used = outs(devices, clock).front().endpoint;
    page.select(used);
    settle();
    CHECK(page.findChild<QWidget *>(QStringLiteral("usedBy")));
    page.removeCurrent();
    CHECK(devices.endpoint(used) && outs(devices, clock).size() == 1);
    devices.setAudioLister([](bool inputs) { return inputs ? QStringList{QStringLiteral("Mic")} : QStringList(); });
    CHECK(ports::missing(devices, *devices.endpoint(used)));
    CHECK(ports::describe(devices, *devices.endpoint(used)) == QStringLiteral("Spk 2 (not here)"));
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("DmTest"));
    timecodes();
    audio();
    std::printf(failures ? "%d failure(s)\n" : "devicemanager: ok\n", failures);
    return failures ? 1 : 0;
}
