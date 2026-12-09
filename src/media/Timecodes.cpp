#include "Timecodes.h"

#include <miniaudio.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

namespace pxs::devicemanager {

void TcClock::follow()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_input) return;
    m_input = true;
    m_running = m_has = false;
    m_base = 0;
}

void TcClock::received(const Timecode &tc)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rate = tc.rate;
    m_base = double(tc.toFrames());
    m_at = m_time.nsecsElapsed();
    m_has = true;
}

void TcClock::generate(TcRate rate, const Timecode &start, bool run)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const bool restart = m_input || rate != m_rate || start.toFrames() != m_start;
    const double now = at();
    m_input = false;
    m_rate = rate;
    m_start = start.toFrames();
    m_base = restart ? double(m_start) : now;
    m_at = m_time.nsecsElapsed();
    m_running = run;
}

void TcClock::locate()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_base = double(m_start);
    m_at = m_time.nsecsElapsed();
}

std::optional<TcReading> TcClock::sent() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_input ? !fresh() : !m_running) return std::nullopt;
    return TcReading{at(), m_rate, true, true};
}

TcReading TcClock::shown() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return TcReading{at(), m_rate, m_input ? fresh() : m_running, true};
}

double TcClock::at() const
{
    const bool moving = m_input ? fresh() : m_running;
    return m_base + (moving ? double(m_time.nsecsElapsed() - m_at) * 1e-9 * Timecode::realFps(m_rate) : 0);
}

namespace {

// An audio output for LTC (miniaudio, 48 kHz float, with the device's own channels); opened on the router's thread
class LtcDevice : public TimecodeRouter::AudioDevice
{
public:
    static constexpr int kRate = 48000;
    ~LtcDevice() override
    {
        if (m_open) ma_device_uninit(&m_device); // waits for its callback
        if (m_context) ma_context_uninit(&m_ctx);
    }
    bool openPlayback(const QString &name, Playback cb, QString *error) override
    {
        const auto fail = [&](const QString &why) { if (error) *error = why; return false; };
        m_playback = std::move(cb);
        if (ma_context_init(nullptr, 0, nullptr, &m_ctx) != MA_SUCCESS) return fail(QStringLiteral("No audio system"));
        m_context = true;
        ma_device_config config = ma_device_config_init(ma_device_type_playback);
        ma_device_id id{};
        if (!name.isEmpty() && name != QLatin1String("@default")) {
            ma_device_info *list = nullptr;
            ma_uint32 count = 0;
            bool found = false;
            if (ma_context_get_devices(&m_ctx, &list, &count, nullptr, nullptr) == MA_SUCCESS)
                for (ma_uint32 i = 0; i < count && !found; ++i)
                    if (QString::fromUtf8(list[i].name) == name) { id = list[i].id; found = true; }
            if (!found) return fail(QStringLiteral("\"%1\" not found").arg(name));
            config.playback.pDeviceID = &id;
        }
        config.sampleRate = kRate;
        config.playback.format = ma_format_f32;
        config.playback.channels = 0;
        config.noClip = MA_TRUE;
        config.pUserData = this;
        config.dataCallback = [](ma_device *d, void *out, const void *, ma_uint32 frames) {
            static_cast<LtcDevice *>(d->pUserData)->m_playback(static_cast<float *>(out), int(frames), int(d->playback.channels));
        };
        if (ma_device_init(&m_ctx, &config, &m_device) != MA_SUCCESS) return fail(QStringLiteral("The audio output cannot be opened"));
        m_open = true;
        m_name = QString::fromUtf8(m_device.playback.name);
        if (ma_device_start(&m_device) != MA_SUCCESS) return fail(QStringLiteral("%1 cannot start").arg(m_name));
        return true;
    }
    QString name() const override { return m_name; }
    int channels() const override { return m_open ? int(m_device.playback.channels) : 0; }

private:
    ma_context m_ctx{};
    ma_device m_device{};
    bool m_context = false, m_open = false;
    Playback m_playback;
    QString m_name;
};

quint64 channelId(const pxs::core::device::Patch &p) { return p.endpoint * 1000 + quint64(p.channel); }

} // namespace

Timecodes::Timecodes(Context &context, TimecodeExtra extra)
    : m_context(context), m_extra(std::move(extra)), m_router([] { return std::make_unique<LtcDevice>(); }, LtcDevice::kRate)
{
    connect(&m_context.devices, &dev::Devices::changed, this, [this] { sync(); });
    connect(&m_context.router, &Router::muteChanged, this, [this] { sync(); });
    // An input pulled out is let go, one plugged back in is read again
    connect(&m_media, &QMediaDevices::audioInputsChanged, this, [this] { sync(); });
    m_context.history.addState({[this] { return snapshot(); }, [this](const QJsonObject &o) { restore(o); }});
}

Timecodes::~Timecodes()
{
    m_router.configure({}, {}, {});
    for (auto &[id, t] : m_clocks) closeInput(t);
}

Timecodes::Settings Timecodes::settings(quint64 id) const
{
    const auto i = m_settings.find(id);
    return i == m_settings.end() ? Settings() : i->second;
}

void Timecodes::setSettings(quint64 id, const Settings &s)
{
    m_settings[id] = s;
    sync();
    emit changed();
}

void Timecodes::locate(quint64 id)
{
    if (const auto i = m_clocks.find(id); i != m_clocks.end()) i->second.clock->locate();
}

QString Timecodes::text(quint64 id) const
{
    const auto i = m_clocks.find(id);
    if (i == m_clocks.end()) return QStringLiteral("--:--:--:--");
    const TcReading r = i->second.clock->shown();
    if (!i->second.inputKey.isEmpty() && !r.running) return i->second.last.isEmpty() ? QStringLiteral("--:--:--:--") : i->second.last;
    return Timecode::fromFrames(int64_t(std::floor(r.frames + 1e-6)), r.rate).toString();
}

bool Timecodes::online(quint64 id) const
{
    if (m_context.router.muted(Kind::Timecode)) return false;
    const auto i = m_clocks.find(id);
    return i != m_clocks.end() && (i->second.inputKey.isEmpty() || i->second.midi || i->second.audio);
}

QString Timecodes::listening(quint64 id) const
{
    const auto i = m_clocks.find(id);
    return i == m_clocks.end() ? QString() : i->second.listening;
}

QString Timecodes::status(quint64 id, const pxs::core::device::Patch &p) const
{
    const auto *e = m_context.devices.endpoint(p.endpoint);
    if (!e) return QString();
    if (m_context.router.muted(e->kind)) return tr("Muted");
    if (e->kind == Kind::Audio) return m_router.audioStatus(channelId(p));
    return loops(id, p.endpoint) ? tr("Not sent: the port the timecode is read from") : m_router.midiStatus(p.endpoint);
}

QString Timecodes::extraStatus(quint64 id) const
{
    const auto i = m_clocks.find(id);
    return i == m_clocks.end() || !i->second.extra ? QString() : i->second.extra->status();
}

QJsonObject Timecodes::toJson() const
{
    QJsonObject all;
    for (const auto &[id, s] : m_settings) {
        const auto *d = m_context.devices.find(id);
        if (!d || d->kind != Kind::Timecode) continue; // what a removed clock was is not kept: a new one would take it
        all.insert(QString::number(id), QJsonObject{{"rate", int(s.rate)}, {"start", s.start}, {"run", s.run}, {"extra", s.extra}});
    }
    return all;
}

QJsonObject Timecodes::snapshot() const
{
    QJsonObject all = toJson();
    for (auto i = all.begin(); i != all.end(); ++i) {
        QJsonObject o = i->toObject();
        o.insert("run", false);
        *i = o;
    }
    return all;
}

void Timecodes::fromJson(const QJsonObject &all)
{
    for (auto i = all.begin(); i != all.end(); ++i) {
        const QJsonObject o = i->toObject();
        Settings s;
        s.rate = TcRate(std::clamp(o.value("rate").toInt(1), 0, 3));
        s.start = o.value("start").toString(s.start);
        s.run = o.value("run").toBool();
        s.extra = o.value("extra").toBool();
        m_settings[i.key().toULongLong()] = s;
    }
}

void Timecodes::restore(const QJsonObject &saved)
{
    std::map<quint64, Settings> was;
    was.swap(m_settings);
    fromJson(saved);
    for (auto &[id, s] : m_settings) s.run = was.count(id) && was[id].run;
    sync();
}

void Timecodes::sync()
{
    // The clocks that are gone first, with what was set for them: the id of a removed device is given again to one of its name
    for (auto i = m_clocks.begin(); i != m_clocks.end();) {
        const auto *d = m_context.devices.find(i->first);
        if (d && d->kind == Kind::Timecode) { ++i; continue; }
        closeInput(i->second);
        m_settings.erase(i->first);
        i = m_clocks.erase(i);
    }
    const bool off = m_context.router.muted(Kind::Timecode);
    std::vector<TimecodeRouter::Stream> streams;
    std::map<quint64, MidiOutput> midi;
    std::map<quint64, AudioChannelOutput> audio;
    for (const auto *d : m_context.devices.all()) {
        if (d->kind != Kind::Timecode) continue;
        const quint64 id = d->id;
        Clock &t = m_clocks[id];
        if (!t.clock) t.clock = std::make_shared<TcClock>();
        if (off) {
            closeInput(t);
            t.extra.reset();
            continue;
        }
        openInput(t, *d);
        const Settings s = settings(id);
        if (t.inputKey.isEmpty()) t.clock->generate(s.rate, Timecode::parse(s.start, s.rate).value_or(Timecode{0, 0, 0, 0, s.rate}), s.run);
        else t.clock->follow();

        TimecodeRouter::Stream stream;
        stream.output = id;
        stream.read = [clock = t.clock] { return clock->sent(); };
        for (const auto &p : d->patches) {
            if (p.direction != Direction::Out) continue;
            const auto *e = m_context.devices.endpoint(p.endpoint);
            if (!e || m_context.router.muted(e->kind)) continue;
            if (e->kind == Kind::Midi && !loops(id, p.endpoint)) {
                QString port = qs(e->midiPort); // "@virtual": the router takes the application's own port of that name
                if (port.isEmpty()) port = pxs::midi::outputNames().value(0); // the first port of the machine
                midi[p.endpoint] = MidiOutput{p.endpoint, qs(e->name), port};
                stream.routes << tcroute::midi(p.endpoint);
            } else if (e->kind == Kind::Audio) {
                audio[channelId(p)] = AudioChannelOutput{channelId(p), qs(e->name), qs(e->audioDevice), p.channel - 1};
                stream.routes << tcroute::audio(channelId(p));
            }
        }
        streams.push_back(std::move(stream));

        const QString name = m_context.appName + QLatin1Char(' ') + qs(d->name);
        if (!s.extra || !m_extra.make) {
            t.extra.reset();
        } else if (!t.extra || t.extraName != name) {
            t.extra.reset();
            t.extra = m_extra.make(name, [clock = t.clock] { return clock->shown(); });
            t.extraName = name;
        }
    }
    std::vector<MidiOutput> midiList;
    for (const auto &[key, m] : midi) midiList.push_back(m);
    std::vector<AudioChannelOutput> audioList;
    for (const auto &[key, a] : audio) audioList.push_back(a);
    m_midiRoutes = int(midiList.size());
    m_audioRoutes = int(audioList.size());
    m_router.configure(std::move(streams), std::move(midiList), std::move(audioList));
}

// Sending on the hardware port the timecode is read from would feed it back (the application's own ports are two: no loop)
bool Timecodes::loops(quint64 device, quint64 endpoint) const
{
    const auto *d = m_context.devices.find(device);
    const auto *out = m_context.devices.endpoint(endpoint);
    if (!d || !out || out->isVirtual()) return false;
    for (const auto &p : d->patches) {
        const auto *in = p.direction == Direction::In ? m_context.devices.endpoint(p.endpoint) : nullptr;
        if (in && in->kind == Kind::Midi && !in->isVirtual() && in->midiPort == out->midiPort) return true;
    }
    return false;
}

void Timecodes::closeInput(Clock &t)
{
    if (t.midi) t.midi->stop(t.token);
    t.midi.reset();
    t.audio.reset();
    t.inputKey.clear();
    t.listening.clear();
    t.last.clear();
}

void Timecodes::openInput(Clock &t, const pxs::core::device::Device &d)
{
    const pxs::core::device::Endpoint *e = nullptr;
    for (const auto &p : d.patches)
        if (p.direction == Direction::In && !e) e = m_context.devices.endpoint(p.endpoint);
    if (!e) return closeInput(t);
    const bool muted = m_context.router.muted(e->kind);
    // Part of the key: a port pulled out is let go, and opened again once it is back
    const bool there = e->kind == Kind::Audio ? !AudioTap::input(qs(e->audioDevice)).isNull()
                                              : e->isVirtual() || e->midiPort.empty() || pxs::midi::inputNames().contains(qs(e->midiPort));
    const QString key = QStringLiteral("%1/%2/%3/%4/%5/%6").arg(e->id).arg(qs(e->name), qs(e->midiPort), qs(e->audioDevice)).arg(muted).arg(there);
    if (key == t.inputKey && (t.midi || t.audio)) return;
    closeInput(t);
    t.inputKey = key; // read from there, whether it opens or not: never a clock made here instead
    if (muted) { t.listening = tr("Muted"); return; }
    const quint64 id = d.id;
    // On the owner's thread: the frame read
    const auto got = [this, id](const QString &protocol, const QString &from, const Timecode &tc) {
        const auto i = m_clocks.find(id);
        if (i == m_clocks.end()) return;
        i->second.clock->received(tc);
        i->second.last = tc.toString();
        if (heard) heard(protocol, from, tc);
    };
    if (e->kind == Kind::Midi) {
        QString error;
        // A virtual port is the one the devices hold already, by the same name
        t.midi = e->isVirtual() ? pxs::midi::virtualInput(qs(pxs::core::device::virtualPortName(*e, Direction::In)), &error)
                                : pxs::midi::openInput(qs(e->midiPort), &error);
        if (!t.midi) { t.listening = error; return; }
        t.listening = t.midi->name();
        t.token = t.midi->listen([this, got, decoder = std::make_shared<mtc::Decoder>(), name = t.listening](const uint8_t *msg, size_t len) {
            if (!decoder->push(msg, len) || !decoder->current()) return;
            QMetaObject::invokeMethod(this, [got, name, tc = *decoder->current()] { got(QStringLiteral("MTC"), name, tc); }, Qt::QueuedConnection);
        });
    } else if (e->kind == Kind::Audio) {
        const QString device = qs(e->audioDevice);
        auto tap = std::make_unique<AudioTap>(device);
        if (!tap->ok()) { t.listening = tap->error(); return; }
        t.listening = ports::label(*e);
        auto decoder = std::make_shared<ltc::Decoder>(tap->sampleRate());
        // Pushed 10 ms at a time: the decoder keeps only the last frame between two takes
        const size_t step = size_t(std::max(100, tap->sampleRate() / 100));
        const QString name = qs(e->name);
        tap->setCallback([got, decoder, step, name](const float *samples, size_t n) {
            for (size_t i = 0; i < n; i += step) {
                decoder->push(samples + i, std::min(step, n - i));
                if (const auto tc = decoder->take()) got(QStringLiteral("LTC"), name, *tc);
            }
        });
        t.audio = std::move(tap);
    }
}

} // namespace pxs::devicemanager
