// The timecodes, running whatever page is shown. A timecode device is one clock:
//  - read from its In patch (MTC on a MIDI port, LTC on an audio input), else made here (rate, start, run);
//  - sent to its Out patches (MTC on MIDI ports, LTC on channels of audio outputs, pxs-qt's TimecodeRouter);
//  - and, when the host gives one, to an output of its own (TimecodeExtra: an NDI source…).
// Muting Timecode stops everything; muting MIDI or Audio stops what goes through them.
#pragma once
#include "AudioTap.h"
#include <pxs/devicemanager/Context.h>

#include <pxs/Midi.h>
#include <pxs/TimecodeOutputs.h>

#include <QElapsedTimer>
#include <QJsonObject>
#include <QMediaDevices>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace pxs::devicemanager {

// A clock read by the outputs from their own threads
class TcClock
{
public:
    TcClock() { m_time.start(); }
    void follow(); // what comes in is the time
    void received(const Timecode &tc);
    void generate(TcRate rate, const Timecode &start, bool run); // the clock made here
    void locate();
    std::optional<TcReading> sent() const; // what MTC and LTC send: nothing while stopped, or while nothing comes in
    TcReading shown() const;               // what is on screen: held when stopped

private:
    bool fresh() const { return m_has && m_time.nsecsElapsed() - m_at < 200'000'000; }
    double at() const;
    mutable std::mutex m_mutex;
    QElapsedTimer m_time;
    TcRate m_rate = TcRate::Fps25;
    int64_t m_start = 0;
    double m_base = 0;
    qint64 m_at = 0;
    bool m_input = false, m_running = false, m_has = false;
};

// One more place a clock can be sent, given by the host
class TimecodeOutput
{
public:
    virtual ~TimecodeOutput() = default;
    virtual QString status() const = 0;
};
struct TimecodeExtra {
    QString label; // "ATC · NDI"
    std::function<std::unique_ptr<TimecodeOutput>(const QString &name, std::function<TcReading()> read)> make;
};

class Timecodes : public QObject
{
    Q_OBJECT
public:
    struct Settings {
        TcRate rate = TcRate::Fps25;
        QString start = QStringLiteral("01:00:00:00");
        bool run = false, extra = false;
    };

    // Registers its settings with the history of the context, so that a step to undo keeps them
    explicit Timecodes(Context &context, TimecodeExtra extra = {});
    ~Timecodes() override;

    const TimecodeExtra &extra() const { return m_extra; }
    Settings settings(quint64 id) const;
    void setSettings(quint64 id, const Settings &s);
    void locate(quint64 id);
    QString text(quint64 id) const; // "--:--:--:--": nothing comes in
    // Made here, a timecode is there as soon as it exists; read, once its input is open
    bool online(quint64 id) const;
    QString listening(quint64 id) const;                                    // what is read, or why nothing is
    QString status(quint64 id, const pxs::core::device::Patch &p) const;    // what an Out patch is doing
    QString extraStatus(quint64 id) const;
    int midiRoutes() const { return m_midiRoutes; }   // the MIDI ports MTC is sent to now
    int audioRoutes() const { return m_audioRoutes; } // the audio channels LTC is sent to now

    QJsonObject toJson() const;                   // of the clocks that exist
    void fromJson(const QJsonObject &all);        // before the devices are loaded
    QJsonObject snapshot() const;                 // for a step to undo: without the transport (a clock is not stopped by an undo)
    void restore(const QJsonObject &saved);

    std::function<void(const QString &protocol, const QString &from, const Timecode &tc)> heard;

signals:
    void changed(); // the settings: to be saved

private:
    struct Clock {
        std::shared_ptr<TcClock> clock;
        std::unique_ptr<TimecodeOutput> extra;
        QString extraName;
        QString inputKey, listening, last; // inputKey empty: made here
        std::shared_ptr<pxs::midi::SharedInput> midi;
        int token = 0;
        std::unique_ptr<AudioTap> audio;
    };
    void sync(); // the devices as they are now: inputs opened and closed, the router patched
    bool loops(quint64 device, quint64 endpoint) const;
    void closeInput(Clock &t);
    void openInput(Clock &t, const pxs::core::device::Device &d);

    Context &m_context;
    TimecodeExtra m_extra;
    std::map<quint64, Settings> m_settings;
    std::map<quint64, Clock> m_clocks;
    QMediaDevices m_media;
    TimecodeRouter m_router;
    int m_midiRoutes = 0, m_audioRoutes = 0;
};

} // namespace pxs::devicemanager
