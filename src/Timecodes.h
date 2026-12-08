// The timecodes of the Device Manager, running whatever page is shown. A timecode device is one clock:
//  - read from its In patch (MTC on a MIDI port, LTC on an audio input), else made here (rate, start, run);
//  - sent to its Out patches (MTC on MIDI ports, LTC on channels of audio outputs, pxs-qt's TimecodeRouter);
//  - and, as ATC, in the frames of an NDI source (NdiAtc.h; pxs-core has no video endpoint to patch yet).
#pragma once
#include "Common.h"
#include "NdiAtc.h"

#include <pxs/Devices.h>
#include <pxs/Midi.h>
#include <pxs/TimecodeOutputs.h>

#include <miniaudio.h>

#include <QElapsedTimer>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <set>

// A clock read by the outputs from their own threads
class TcClock
{
public:
    TcClock() { m_time.start(); }
    void follow() // what comes in is the time
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_input) return;
        m_input = true;
        m_running = m_has = false;
        m_base = 0;
    }
    void received(const Timecode &tc)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_rate = tc.rate;
        m_base = double(tc.toFrames());
        m_at = m_time.nsecsElapsed();
        m_has = true;
    }
    // The clock made here
    void generate(TcRate rate, const Timecode &start, bool run)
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
    void locate()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_base = double(m_start);
        m_at = m_time.nsecsElapsed();
    }
    // What MTC and LTC send: nothing while stopped, or while nothing comes in
    std::optional<TcReading> sent() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_input ? !fresh() : !m_running) return std::nullopt;
        return TcReading{at(), m_rate, true, true};
    }
    // What is on screen and in the NDI frames: held when stopped
    TcReading shown() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return TcReading{at(), m_rate, m_input ? fresh() : m_running, true};
    }

private:
    bool fresh() const { return m_has && m_time.nsecsElapsed() - m_at < 200'000'000; }
    double at() const
    {
        const bool moving = m_input ? fresh() : m_running;
        return m_base + (moving ? double(m_time.nsecsElapsed() - m_at) * 1e-9 * Timecode::realFps(m_rate) : 0);
    }
    mutable std::mutex m_mutex;
    QElapsedTimer m_time;
    TcRate m_rate = TcRate::Fps25;
    int64_t m_start = 0;
    double m_base = 0;
    qint64 m_at = 0;
    bool m_input = false, m_running = false, m_has = false;
};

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
        if (!name.isEmpty()) {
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

class Timecodes : public QObject
{
public:
    struct Settings {
        TcRate rate = TcRate::Fps25;
        QString start = QStringLiteral("01:00:00:00");
        bool run = false, ndi = false;
    };

    explicit Timecodes(pxs::devices::Devices &devices)
        : m_dev(devices), m_router([] { return std::make_unique<LtcDevice>(); }, LtcDevice::kRate)
    {
        connect(&m_dev, &pxs::devices::Devices::changed, this, [this] { sync(); });
    }
    ~Timecodes() override
    {
        m_router.configure({}, {}, {});
        for (auto &[id, t] : m_timecodes) closeInput(t);
    }

    Settings settings(quint64 id) const { const auto i = m_settings.find(id); return i == m_settings.end() ? Settings() : i->second; }
    void setSettings(quint64 id, const Settings &s)
    {
        m_settings[id] = s;
        sync();
    }
    void locate(quint64 id) { if (auto *t = find(id)) t->clock->locate(); }
    // The clock of a device, as text ("--:--:--:--": nothing comes in)
    QString text(quint64 id) const
    {
        const auto i = m_timecodes.find(id);
        if (i == m_timecodes.end()) return QStringLiteral("--:--:--:--");
        const TcReading r = i->second.clock->shown();
        if (!i->second.inputKey.isEmpty() && !r.running) return i->second.last.isEmpty() ? QStringLiteral("--:--:--:--") : i->second.last;
        return Timecode::fromFrames(int64_t(std::floor(r.frames + 1e-6)), r.rate).toString();
    }
    // Made here, a timecode is there as soon as it exists; read, it is there once its input is open (the registry knows no timecode that is not
    // patched on a port that is open, and a generator is patched on none)
    // Muted: nothing is read, nothing is sent (the clocks and their settings stay); back, everything is opened again
    void setMuted(bool muted) { if (m_muted != muted) { m_muted = muted; sync(); } }
    bool online(quint64 id) const
    {
        if (m_muted) return false;
        const auto i = m_timecodes.find(id);
        return i != m_timecodes.end() && (i->second.inputKey.isEmpty() || i->second.midi || i->second.audio);
    }
    QString listening(quint64 id) const { const auto i = m_timecodes.find(id); return i == m_timecodes.end() ? QString() : i->second.listening; }
    // What an Out patch of a device is doing
    QString status(quint64 id, const pxs::core::device::Patch &p) const
    {
        const auto *e = m_dev.endpoint(p.endpoint);
        if (!e) return QString();
        if (e->kind == pxs::devices::Kind::Audio) return m_router.audioStatus(channelId(p));
        return loops(id, p.endpoint) ? QStringLiteral("Not sent: the port the timecode is read from") : m_router.midiStatus(p.endpoint);
    }
    QString ndiStatus(quint64 id) const { const auto i = m_timecodes.find(id); return i == m_timecodes.end() || !i->second.ndi ? QString() : i->second.ndi->status(); }

    QJsonObject toJson() const
    {
        QJsonObject all;
        for (const auto &[id, s] : m_settings)
            all.insert(QString::number(id), QJsonObject{{"rate", int(s.rate)}, {"start", s.start}, {"run", s.run}, {"ndi", s.ndi}});
        return all;
    }
    // What a step to undo keeps: the settings without the transport (a clock started is not stopped by an undo)
    QJsonObject snapshot() const
    {
        QJsonObject all = toJson();
        for (auto i = all.begin(); i != all.end(); ++i) { QJsonObject o = i->toObject(); o.insert("run", false); *i = o; }
        return all;
    }
    void restore(const QJsonObject &saved)
    {
        std::map<quint64, Settings> was;
        was.swap(m_settings);
        fromJson(saved);
        for (auto &[id, s] : m_settings) s.run = was.count(id) && was[id].run;
        sync();
    }
    void fromJson(const QJsonObject &all) // before the devices are loaded
    {
        for (auto i = all.begin(); i != all.end(); ++i) {
            const QJsonObject o = i->toObject();
            m_settings[i.key().toULongLong()] = Settings{TcRate(std::clamp(o.value("rate").toInt(1), 0, 3)), o.value("start").toString(), o.value("run").toBool(), o.value("ndi").toBool()};
        }
    }

    // The devices as they are now: inputs opened and closed, the router patched, the NDI sources made
    void sync()
    {
        using namespace pxs::devices;
        if (m_muted) {
            m_router.configure({}, {}, {});
            for (auto &[id, t] : m_timecodes) { closeInput(t); t.ndi.reset(); }
            return;
        }
        std::set<quint64> present;
        std::vector<TimecodeRouter::Stream> streams;
        std::map<quint64, MidiOutput> midi;
        std::map<quint64, AudioChannelOutput> audio;
        for (const auto *d : m_dev.all()) {
            if (d->kind != Kind::Timecode) continue;
            const quint64 id = d->id;
            present.insert(id);
            Timecode_ &t = m_timecodes[id];
            if (!t.clock) t.clock = std::make_shared<TcClock>();
            openInput(t, *d);
            const Settings s = settings(id);
            if (t.inputKey.isEmpty()) t.clock->generate(s.rate, Timecode::parse(s.start, s.rate).value_or(Timecode{0, 0, 0, 0, s.rate}), s.run);
            else t.clock->follow();

            TimecodeRouter::Stream stream;
            stream.output = id;
            stream.read = [clock = t.clock] { return clock->sent(); };
            for (const auto &p : d->patches) {
                if (p.direction != Direction::Out) continue;
                const auto *e = m_dev.endpoint(p.endpoint);
                if (!e) continue;
                if (e->kind == Kind::Midi && !loops(id, p.endpoint)) {
                    QString port = QString::fromStdString(e->midiPort);
                    if (port.isEmpty()) port = pxs::midi::outputNames().value(0); // the first port of the machine
                    midi[p.endpoint] = MidiOutput{p.endpoint, QString::fromStdString(e->name), port};
                    stream.routes << tcroute::midi(p.endpoint);
                } else if (e->kind == Kind::Audio) {
                    audio[channelId(p)] = AudioChannelOutput{channelId(p), QString::fromStdString(e->name), QString::fromStdString(e->audioDevice), p.channel - 1};
                    stream.routes << tcroute::audio(channelId(p));
                }
            }
            streams.push_back(std::move(stream));

            const QString source = QStringLiteral("Synop ") + QString::fromStdString(d->name);
            if (!s.ndi) t.ndi.reset();
            else if (!t.ndi || t.ndi->name() != source) {
                t.ndi.reset();
                t.ndi = std::make_unique<NdiAtc>(source, [clock = t.clock] { return clock->shown(); });
            }
        }
        for (auto i = m_timecodes.begin(); i != m_timecodes.end();) {
            if (present.count(i->first)) { ++i; continue; }
            closeInput(i->second);
            i = m_timecodes.erase(i);
        }
        std::vector<MidiOutput> midiList;
        for (const auto &[key, m] : midi) midiList.push_back(m);
        std::vector<AudioChannelOutput> audioList;
        for (const auto &[key, a] : audio) audioList.push_back(a);
        m_router.configure(std::move(streams), std::move(midiList), std::move(audioList));
    }

private:
    struct Timecode_ {
        std::shared_ptr<TcClock> clock;
        std::unique_ptr<NdiAtc> ndi;
        QString inputKey, listening, last; // inputKey empty: made here
        std::shared_ptr<pxs::midi::SharedInput> midi;
        int token = 0;
        std::unique_ptr<AudioTap> audio;
    };
    static quint64 channelId(const pxs::core::device::Patch &p) { return p.endpoint * 1000 + quint64(p.channel); }
    Timecode_ *find(quint64 id) { const auto i = m_timecodes.find(id); return i == m_timecodes.end() ? nullptr : &i->second; }
    // Sending on the hardware port the timecode is read from would feed it back (the application's own ports are two: no loop)
    bool loops(quint64 device, quint64 endpoint) const
    {
        const auto *d = m_dev.find(device);
        const auto *out = m_dev.endpoint(endpoint);
        if (!d || !out || out->isVirtual()) return false;
        for (const auto &p : d->patches) {
            const auto *in = p.direction == pxs::devices::Direction::In ? m_dev.endpoint(p.endpoint) : nullptr;
            if (in && in->kind == pxs::devices::Kind::Midi && !in->isVirtual() && in->midiPort == out->midiPort) return true;
        }
        return false;
    }
    void closeInput(Timecode_ &t)
    {
        if (t.midi) t.midi->stop(t.token);
        t.midi.reset();
        t.audio.reset();
        t.inputKey.clear();
        t.listening.clear();
        t.last.clear();
    }
    void openInput(Timecode_ &t, const pxs::core::device::Device &d)
    {
        using namespace pxs::devices;
        const pxs::core::device::Endpoint *e = nullptr;
        for (const auto &p : d.patches)
            if (p.direction == Direction::In && !e) e = m_dev.endpoint(p.endpoint);
        const QString key = !e ? QString()
                               : QStringLiteral("%1/%2/%3/%4").arg(e->id).arg(QString::fromStdString(e->name), QString::fromStdString(e->midiPort), QString::fromStdString(e->audioDevice));
        if (key == t.inputKey && (key.isEmpty() || t.midi || t.audio)) return;
        closeInput(t);
        if (!e) return;
        t.inputKey = key;
        const quint64 id = d.id;
        // On the owner's thread: the frame read
        const auto got = [this, id](const QString &protocol, const QString &from, const Timecode &tc) {
            auto *t = find(id);
            if (!t) return;
            t->clock->received(tc);
            t->last = tc.toString();
            logEvent(EventLog::TimecodeIn, [&] { return QStringLiteral("%1 · %2 · %3").arg(protocol, from, tc.toString()); });
        };
        if (e->kind == Kind::Midi) {
            QString err;
            // A virtual port is the one the devices hold already, by the same name
            t.midi = e->isVirtual() ? pxs::midi::virtualInput(QString::fromStdString(pxs::core::device::virtualPortName(*e, Direction::In)), &err)
                                    : pxs::midi::openInput(QString::fromStdString(e->midiPort), &err);
            if (!t.midi) { t.listening = err; return; }
            t.listening = t.midi->name();
            t.token = t.midi->listen([this, got, decoder = std::make_shared<mtc::Decoder>(), name = t.listening](const uint8_t *msg, size_t len) {
                if (!decoder->push(msg, len) || !decoder->current()) return;
                QMetaObject::invokeMethod(this, [got, name, tc = *decoder->current()] { got(QStringLiteral("MTC"), name, tc); }, Qt::QueuedConnection);
            });
        } else if (e->kind == Kind::Audio) {
            const QString name = QString::fromStdString(e->name);
            t.listening = QString::fromStdString(e->audioDevice);
            t.audio = std::make_unique<AudioTap>(t.listening);
            auto decoder = std::make_shared<ltc::Decoder>(t.audio->sampleRate());
            // Pushed 10 ms at a time: the decoder keeps only the last frame between two takes, and each one is logged
            const size_t step = size_t(std::max(100, t.audio->sampleRate() / 100));
            t.audio->setCallback([got, decoder, step, name](const float *samples, size_t n) {
                for (size_t i = 0; i < n; i += step) {
                    decoder->push(samples + i, std::min(step, n - i));
                    if (const auto tc = decoder->take()) got(QStringLiteral("LTC"), name, *tc);
                }
            });
        }
    }

    pxs::devices::Devices &m_dev;
    std::map<quint64, Settings> m_settings;
    std::map<quint64, Timecode_> m_timecodes;
    TimecodeRouter m_router;
    bool m_muted = false;
};
