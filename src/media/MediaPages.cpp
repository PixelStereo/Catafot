#include "MediaPages.h"
#include <pxs/devicemanager/Absent.h>

#include "AudioGen.h"

#include <pxs/Midi.h>
#include <pxs/Theme.h>

#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>
#include <set>
#include <memory>
#include <vector>
#include <string>
#include <algorithm>

namespace pxs::devicemanager {

// ---- Timecode

TimecodePage::TimecodePage(Context &context, Timecodes &timecodes)
    : ListPage(context, Kind::Timecode, tr("No timecode yet.\nPress + to make a clock, or to read one from MIDI (MTC) or audio (LTC).")), m_timecodes(timecodes)
{
    connect(&context.router, &Router::muteChanged, this, [this] { refresh(); });
}

std::vector<ListPage::Row> TimecodePage::list() const
{
    std::vector<Row> out;
    for (const Device *d : m_context.devices.all()) {
        if (d->kind != Kind::Timecode) continue;
        QString where = tr("%1 · generator").arg(Timecode::rateName(m_timecodes.settings(d->id).rate));
        int sends = 0;
        bool absent = false;
        for (const Patch &p : d->patches) {
            if (p.direction == Direction::Out) ++sends;
            else if (const Endpoint *e = m_context.devices.endpoint(p.endpoint)) {
                absent = ports::missing(m_context.devices, *e);
                where = tr("%1 · %2").arg(e->kind == Kind::Midi ? tr("MTC") : tr("LTC"), ports::describe(m_context.devices, *e));
            }
        }
        if (sends) where += tr("  → %1").arg(sends);
        out.push_back({d->id, qs(d->name), where, m_timecodes.online(d->id), absent});
    }
    return out;
}

quint64 TimecodePage::create()
{
    quint64 id = 0;
    m_context.history.edit(tr("New Timecode"), [&] { id = m_context.devices.add(Kind::Timecode); });
    return id;
}

void TimecodePage::destroy(quint64 id)
{
    m_context.history.edit(tr("Remove Timecode"), [&] {
        const Device *d = m_context.devices.find(id);
        if (!d) return;
        const std::vector<Patch> patches = d->patches;
        ports::removeDevice(m_context.devices, id);
        for (const Patch &p : patches) forget(p.endpoint);
    });
}

// The MIDI ports offered: the machine's, and the virtual ones (the application's, and any there is)
std::vector<Endpoint> TimecodePage::midiPorts(bool inputs) const
{
    std::vector<Endpoint> out;
    std::set<std::string> keys;
    const auto offer = [&](const Endpoint &e) { if (keys.insert(e.key()).second) out.push_back(e); };
    for (const QString &name : inputs ? pxs::midi::inputNames() : pxs::midi::outputNames()) offer(ports::midi(name));
    for (const Endpoint *e : m_context.devices.endpoints())
        if (e->kind == Kind::Midi) offer(*e); // the virtual ones, and the ports that are used but not here now
    offer(ports::virtualMidi(m_context.appName + QStringLiteral(" Midi")));
    return out;
}

std::vector<Endpoint> TimecodePage::audioPorts(bool inputs) const
{
    std::vector<Endpoint> out;
    std::set<std::string> keys;
    const auto offer = [&](const Endpoint &e) { if (keys.insert(e.key()).second) out.push_back(e); };
    offer(ports::audio(QStringLiteral("@default")));
    for (const QString &name : m_context.devices.audioDeviceNames(inputs)) offer(ports::audio(name));
    return out;
}

void TimecodePage::connectClock(quint64 id, const Endpoint &to, Direction direction, int channel)
{
    const bool existed = ports::find(m_context.devices, to) != 0;
    if (ports::connect(m_context.devices, id, to, direction, channel) && !existed && to.kind == Kind::Audio)
        m_made.insert(ports::find(m_context.devices, to));
}

void TimecodePage::forget(quint64 endpoint)
{
    const Endpoint *e = m_context.devices.endpoint(endpoint);
    if (!e || !m_made.count(endpoint) || !ports::users(m_context.devices, endpoint).empty()) return;
    if (e->name == ports::audio(qs(e->audioDevice)).name) m_context.devices.removeEndpoint(endpoint); // one that was named is kept
}

void TimecodePage::setSource(quint64 id, const std::optional<Endpoint> &from)
{
    m_context.history.edit(tr("Edit Timecode"), [&] {
        const Device *d = m_context.devices.find(id);
        if (!d) return;
        const std::vector<Patch> patches = d->patches;
        for (const Patch &p : patches)
            if (p.direction == Direction::In) ports::disconnect(m_context.devices, id, p);
        if (from) connectClock(id, *from, Direction::In);
        for (const Patch &p : patches)
            if (p.direction == Direction::In) forget(p.endpoint);
    });
    refresh();
}

void TimecodePage::setOutput(quint64 id, const Endpoint &to, bool on, int channel)
{
    m_context.history.edit(tr("Edit Timecode"), [&] {
        const Device *d = m_context.devices.find(id);
        if (!d) return;
        const quint64 eid = ports::find(m_context.devices, to);
        std::vector<Patch> there;
        for (const Patch &p : d->patches)
            if (p.direction == Direction::Out && eid && p.endpoint == eid) there.push_back(p);
        // The new one first: its port is then used, and is not removed between the two
        if (on) connectClock(id, to, Direction::Out, channel);
        for (const Patch &p : there)
            if (!on || p.channel != channel) ports::disconnect(m_context.devices, id, p);
        if (!on) forget(eid);
    });
    refresh();
}

QString TimecodePage::signature(quint64 id) const
{
    const Device *d = m_context.devices.find(id);
    if (!d) return {};
    QStringList parts;
    for (const Patch &p : d->patches) parts << QStringLiteral("%1/%2/%3").arg(p.endpoint).arg(int(p.direction)).arg(p.channel);
    for (const bool inputs : {true, false}) {
        for (const Endpoint &e : midiPorts(inputs)) parts << qs(e.key());
        for (const Endpoint &e : audioPorts(inputs)) parts << qs(e.key());
    }
    return parts.join(QLatin1Char(';'));
}

QWidget *TimecodePage::inspect(quint64 id)
{
    const Device *d = m_context.devices.find(id);
    if (!d) return nullptr;
    auto *page = new QWidget;
    auto *v = new QVBoxLayout(page);
    auto *form = new QFormLayout;
    nameField(form, [this, id] { return m_context.devices.nameOf(id); }, [this, id](const QString &name) { renameDevice(id, name); });

    std::optional<Endpoint> in;
    for (const Patch &p : d->patches)
        if (p.direction == Direction::In)
            if (const Endpoint *e = m_context.devices.endpoint(p.endpoint)) in = *e;

    auto *source = new QComboBox;
    source->setObjectName(QStringLiteral("source"));
    auto choices = std::make_shared<std::vector<std::optional<Endpoint>>>();
    source->addItem(tr("Generator"));
    choices->push_back(std::nullopt);
    for (const Endpoint &e : midiPorts(true)) {
        source->addItem(tr("MTC · %1").arg(ports::describe(m_context.devices, e)));
        if (ports::missing(m_context.devices, e)) absent::mark(source, source->count() - 1);
        choices->push_back(e);
    }
    for (const Endpoint &e : audioPorts(true)) {
        source->addItem(tr("LTC · %1").arg(ports::label(e)));
        choices->push_back(e);
    }
    int current = 0;
    for (size_t i = 1; i < choices->size(); ++i)
        if (in && (*choices)[i]->kind == in->kind && (*choices)[i]->key() == in->key()) current = int(i);
    if (in && !current) { // the input it reads is not on this machine now
        source->addItem((in->kind == Kind::Midi ? tr("MTC · %1 (not here)") : tr("LTC · %1 (not here)")).arg(ports::label(*in)));
        choices->push_back(in);
        current = source->count() - 1;
        absent::mark(source, current);
    }
    source->setCurrentIndex(current);
    absent::follow(source);
    form->addRow(tr("Source"), source);
    connect(source, &QComboBox::activated, page, [this, id, choices](int i) {
        if (i >= 0 && size_t(i) < choices->size()) setSource(id, (*choices)[size_t(i)]);
    });

    QLabel *listening = nullptr;
    if (in) {
        listening = new QLabel(m_timecodes.listening(id));
        form->addRow(tr("Listening to"), listening);
    } else {
        const auto s = m_timecodes.settings(id);
        auto *rate = new QComboBox;
        rate->setObjectName(QStringLiteral("rate"));
        for (int r = 0; r < 4; ++r) rate->addItem(Timecode::rateName(TcRate(r)));
        rate->setCurrentIndex(int(s.rate));
        auto *start = new QLineEdit(s.start);
        start->setObjectName(QStringLiteral("start"));
        auto *run = new QCheckBox(tr("Run"));
        run->setObjectName(QStringLiteral("run"));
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
            m_context.history.edit(tr("Edit Timecode"), [&] { m_timecodes.setSettings(id, s); });
            refresh();
        };
        connect(rate, &QComboBox::activated, page, apply);
        connect(start, &QLineEdit::editingFinished, page, apply);
        connect(run, &QCheckBox::toggled, page, apply);
        connect(back, &QPushButton::clicked, page, [this, id] { m_timecodes.locate(id); });
    }
    v->addLayout(form);

    auto *clock = new QLabel(m_timecodes.text(id));
    clock->setObjectName(QStringLiteral("clock"));
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPointSize(48);
    clock->setFont(f);
    clock->setAlignment(Qt::AlignCenter);
    v->addWidget(clock, 1);

    // Where it is sent: MTC on MIDI ports, LTC on a channel of audio outputs, and what the host adds
    auto *title = new QLabel(tr("Sends to"));
    QFont bold = title->font();
    bold.setBold(true);
    title->setFont(bold);
    v->addWidget(title);
    auto *sends = new QFormLayout;
    v->addLayout(sends);
    std::vector<std::pair<QLabel *, Patch>> states;
    std::vector<Endpoint> outputs = midiPorts(false);
    for (const Endpoint &e : audioPorts(false)) outputs.push_back(e);
    // An audio output it is patched on that is not on this machine now
    for (const Patch &p : d->patches)
        if (const Endpoint *e = m_context.devices.endpoint(p.endpoint); e && p.direction == Direction::Out) {
            bool listed = false;
            for (const Endpoint &o : outputs) listed = listed || (o.kind == e->kind && o.key() == e->key());
            if (!listed) outputs.push_back(*e);
        }
    for (const Endpoint &e : outputs) {
        const bool midi = e.kind == Kind::Midi;
        const quint64 eid = ports::find(m_context.devices, e);
        Patch patch;
        patch.endpoint = eid;
        patch.direction = Direction::Out;
        bool on = false;
        for (const Patch &p : d->patches)
            if (eid && p.direction == Direction::Out && p.endpoint == eid) { patch = p; on = true; }
        auto *box = new QCheckBox((midi ? tr("MTC · %1") : tr("LTC · %1")).arg(ports::describe(m_context.devices, e)));
        box->setChecked(on);
        if (ports::missing(m_context.devices, e)) absent::mark(box);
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
        connect(box, &QCheckBox::toggled, page, [this, id, e, channel](bool checked) { setOutput(id, e, checked, channel->value()); });
        connect(channel, &QSpinBox::editingFinished, page, [this, id, e, box, channel, was = patch.channel] {
            if (box->isChecked() && channel->value() != was) setOutput(id, e, true, channel->value());
        });
    }
    QLabel *extraState = nullptr;
    if (m_timecodes.extra().make) {
        auto *box = new QCheckBox(m_timecodes.extra().label);
        box->setChecked(m_timecodes.settings(id).extra);
        extraState = new QLabel;
        sends->addRow(box, extraState);
        connect(box, &QCheckBox::toggled, page, [this, id](bool on) {
            auto s = m_timecodes.settings(id);
            s.extra = on;
            m_context.history.edit(tr("Edit Timecode"), [&] { m_timecodes.setSettings(id, s); });
        });
    }

    auto *beat = new QTimer(page);
    connect(beat, &QTimer::timeout, page, [this, id, clock, states, listening, extraState] {
        clock->setText(m_timecodes.text(id));
        if (listening) listening->setText(m_timecodes.listening(id));
        for (const auto &[label, patch] : states) label->setText(m_timecodes.status(id, patch));
        if (extraState) extraState->setText(m_timecodes.extraStatus(id));
    });
    beat->start(40);
    return page;
}

// ---- Audio: the rows are ports

AudioPage::AudioPage(Context &context)
    : ListPage(context, Kind::Audio, tr("No audio device yet.\nPress + to choose one of this machine: its level shows, and a timecode can be sent on it."))
{
    connect(&context.router, &Router::muteChanged, this, [this] { refresh(); });
    connect(&m_media, &QMediaDevices::audioInputsChanged, this, [this] { refresh(); });
    connect(&m_media, &QMediaDevices::audioOutputsChanged, this, [this] { refresh(); });
}

bool AudioPage::there(const Endpoint &e) const
{
    const QString name = qs(e.audioDevice);
    return name == QLatin1String("@default") || m_context.devices.audioDeviceNames(true).contains(name)
        || m_context.devices.audioDeviceNames(false).contains(name);
}

std::vector<ListPage::Row> AudioPage::list() const
{
    std::vector<Row> out;
    for (const Endpoint *e : m_context.devices.endpoints())
        if (e->kind == Kind::Audio) out.push_back({e->id, qs(e->name), ports::describe(m_context.devices, *e), there(*e), ports::missing(m_context.devices, *e)});
    return out;
}

quint64 AudioPage::create()
{
    // The first device of the machine that has no row yet
    QStringList names{QStringLiteral("@default")};
    for (const bool inputs : {true, false})
        for (const QString &name : m_context.devices.audioDeviceNames(inputs))
            if (!names.contains(name)) names << name;
    for (const QString &name : names) {
        if (ports::find(m_context.devices, ports::audio(name))) continue;
        quint64 id = 0;
        m_context.history.edit(tr("New Audio Port"), [&] { id = m_context.devices.addEndpoint(ports::audio(name)); });
        return id;
    }
    return 0;
}

bool AudioPage::removable(quint64 id) const
{
    return ports::users(m_context.devices, id).empty();
}

void AudioPage::destroy(quint64 id)
{
    m_context.history.edit(tr("Remove Audio Port"), [&] { m_context.devices.removeEndpoint(id); });
}

QString AudioPage::signature(quint64 id) const
{
    const Endpoint *e = m_context.devices.endpoint(id);
    if (!e) return {};
    QString users;
    for (const Device *d : ports::users(m_context.devices, id)) users += qs(d->name) + QLatin1Char(';');
    return users + qs(e->audioDevice) + QLatin1Char(';') + m_context.devices.audioDeviceNames(true).join(QLatin1Char(',')) + QLatin1Char(';')
        + m_context.devices.audioDeviceNames(false).join(QLatin1Char(',')) + (m_context.router.muted(Kind::Audio) ? QStringLiteral(";muted") : QString());
}

QWidget *AudioPage::inspect(quint64 eid)
{
    const Endpoint *e = m_context.devices.endpoint(eid);
    // Muted: no input is read and no test signal plays
    if (!e || m_context.router.muted(Kind::Audio)) return nullptr;
    auto *page = new QWidget;
    auto *v = new QVBoxLayout(page);
    auto *form = new QFormLayout;
    nameField(form, [this, eid] {
        const Endpoint *now = m_context.devices.endpoint(eid);
        return now ? qs(now->name) : QString();
    }, [this, eid](const QString &name) {
        const Endpoint *now = m_context.devices.endpoint(eid);
        if (!now) return;
        Endpoint copy = *now;
        copy.name = ss(name);
        m_context.history.edit(tr("Rename"), [&] { m_context.devices.setEndpoint(copy); });
    });
    // One line for each device of the machine, said to be an input, an output or both
    auto *device = new QComboBox;
    device->setObjectName(QStringLiteral("audioDevice"));
    device->addItem(tr("System default"), QStringLiteral("@default"));
    const QStringList inputs = m_context.devices.audioDeviceNames(true), outputs = m_context.devices.audioDeviceNames(false);
    QStringList names = inputs;
    for (const QString &n : outputs)
        if (!names.contains(n)) names << n;
    for (const QString &n : names)
        device->addItem(inputs.contains(n) && outputs.contains(n) ? tr("%1 (in/out)").arg(n) : inputs.contains(n) ? tr("%1 (in)").arg(n) : tr("%1 (out)").arg(n), n);
    const QString kept = qs(e->audioDevice);
    if (!kept.isEmpty() && device->findData(kept) < 0) {
        device->addItem(tr("%1 (not here)").arg(kept), kept);
        absent::mark(device, device->count() - 1);
    }
    device->setCurrentIndex(std::max(0, device->findData(kept)));
    absent::follow(device);
    form->addRow(tr("Device"), device);
    QStringList users;
    for (const Device *d : ports::users(m_context.devices, eid)) users << qs(d->name);
    if (!users.isEmpty()) {
        auto *used = new QLabel(tr("%1. Another device chosen here takes them along; to remove this port, disconnect them first.").arg(users.join(QStringLiteral(", "))));
        used->setObjectName(QStringLiteral("usedBy"));
        used->setWordWrap(true);
        form->addRow(tr("Used by"), used);
    }
    connect(device, &QComboBox::activated, page, [this, device, eid] {
        const QString name = device->currentData().toString();
        quint64 now = eid;
        m_context.history.edit(tr("Reconnect"), [&] { now = ports::retargetAudio(m_context.devices, eid, name); });
        QTimer::singleShot(0, this, [this, now] { refresh(); select(now); });
    });
    v->addLayout(form);

    const QString chosen = kept.isEmpty() ? QStringLiteral("@default") : kept;
    // The level of what comes in (in dB: the bar, the peak that is held a second, and a mark when it reached full scale)
    if (chosen == QLatin1String("@default") || inputs.contains(chosen)) {
        auto *level = new QProgressBar;
        level->setRange(0, 1000);
        level->setTextVisible(false);
        auto *reading = new QLabel(QStringLiteral("—"));
        v->addWidget(new QLabel(tr("Input level")));
        v->addWidget(level);
        v->addWidget(reading);
        auto *tap = new AudioTap(chosen, page);
        if (!tap->ok()) reading->setText(tap->error());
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
            reading->setText(tr("%1 dB   peak %2 dB%3").arg(rms, 0, 'f', 1).arg(peak->db, 0, 'f', 1).arg(peak->clipped ? tr("   ● clip") : QString()));
            QPalette palette = reading->palette();
            palette.setColor(QPalette::WindowText, peak->clipped ? pxs::current().bad : QPalette().color(QPalette::WindowText));
            reading->setPalette(palette);
            if (peak->since.elapsed() > 1000) peak->clipped = false;
        });
    }

    // The signal to send: on the output of the device, on one channel or both. It starts low
    if (chosen == QLatin1String("@default") || outputs.contains(chosen)) {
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
        auto *player = new audiogen::Player(page);
        const auto apply = [=] {
            const auto sig = audiogen::Signal(signal->currentData().toInt());
            freq->setEnabled(sig == audiogen::Signal::Tone || sig == audiogen::Signal::Beep);
            player->configure(sig, freq->value(), gain->value(), audiogen::Channels(chans->currentData().toInt()));
        };
        apply();
        connect(signal, &QComboBox::currentIndexChanged, page, apply);
        connect(chans, &QComboBox::currentIndexChanged, page, apply);
        connect(freq, &QSpinBox::valueChanged, page, apply);
        connect(gain, &QSpinBox::valueChanged, page, apply);
        connect(play, &QPushButton::toggled, page, [=](bool on) {
            if (on) {
                if (!player->start(chosen, audiogen::Signal(signal->currentData().toInt()), freq->value(), gain->value(), audiogen::Channels(chans->currentData().toInt()))) {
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
            play->setText(on ? QObject::tr("Stop") : QObject::tr("Play"));
        });
    }
    v->addStretch(1);
    return page;
}

} // namespace pxs::devicemanager
