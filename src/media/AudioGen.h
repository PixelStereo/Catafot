// A test signal for an audio output: white or pink noise, a tone, a beep. Played by a sink of the system on the device
// of the endpoint, on the channels asked; it starts low (-30 dB) so that a loudspeaker is not hurt by a first click.
#pragma once
#include <QAudioDevice>
#include <QAudioSink>
#include <QIODevice>
#include <QMediaDevices>
#include <QString>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>

namespace pxs::devicemanager::audiogen {
enum class Signal { White, Pink, Tone, Beep };
enum class Channels { Both, Left, Right };

// The samples, one mono stream: the sink spreads it over the channels
class Source
{
public:
    Signal signal = Signal::Pink;
    double frequency = 1000; // Hz, the tone and the beep
    double gain = 0.0316;    // linear: -30 dB
    explicit Source(int rate = 48000) : m_rate(rate) {}
    void setRate(int rate) { m_rate = std::max(8000, rate); }
    float next()
    {
        float s = 0;
        switch (signal) {
        case Signal::White: s = white(); break;
        case Signal::Pink: s = pink(); break;
        case Signal::Tone: s = tone(); break;
        case Signal::Beep: s = tone() * envelope(); break;
        }
        return s * float(gain);
    }

private:
    float white() { return m_dist(m_rng); }
    // Paul Kellet's filter (the economical one): -3 dB per octave to within ~0.05 dB from 10 Hz to Nyquist
    float pink()
    {
        const float w = white();
        m_b0 = 0.99886f * m_b0 + w * 0.0555179f;
        m_b1 = 0.99332f * m_b1 + w * 0.0750759f;
        m_b2 = 0.96900f * m_b2 + w * 0.1538520f;
        m_b3 = 0.86650f * m_b3 + w * 0.3104856f;
        m_b4 = 0.55000f * m_b4 + w * 0.5329522f;
        m_b5 = -0.7616f * m_b5 - w * 0.0168980f;
        const float out = (m_b0 + m_b1 + m_b2 + m_b3 + m_b4 + m_b5 + m_b6 + w * 0.5362f) * 0.11f;
        m_b6 = w * 0.115926f;
        return out;
    }
    float tone()
    {
        const float s = float(std::sin(m_phase));
        m_phase += 2 * M_PI * frequency / m_rate;
        if (m_phase > 2 * M_PI) m_phase -= 2 * M_PI;
        return s;
    }
    // A beep of 200 ms each second, 5 ms ramps (no click)
    float envelope()
    {
        const int on = m_rate / 5, ramp = std::max(1, m_rate / 200);
        const int i = m_count++ % m_rate;
        if (i >= on) return 0;
        return std::min({1.f, float(i) / float(ramp), float(on - i) / float(ramp)});
    }
    int m_rate;
    double m_phase = 0;
    int m_count = 0;
    std::mt19937 m_rng{12345};
    std::uniform_real_distribution<float> m_dist{-1.f, 1.f};
    float m_b0 = 0, m_b1 = 0, m_b2 = 0, m_b3 = 0, m_b4 = 0, m_b5 = 0, m_b6 = 0;
};

// What the sink reads: interleaved 16-bit samples (every system takes them), the mono stream on the channels chosen
class Stream : public QIODevice
{
public:
    Source source;
    Channels channels = Channels::Both;
    Stream(int rate, int channelCount, QObject *parent = nullptr) : QIODevice(parent), source(rate), m_channels(std::max(1, channelCount)) { open(ReadOnly); }
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return 1 << 20; }
    qint64 writeData(const char *, qint64) override { return -1; }
    qint64 readData(char *data, qint64 max) override
    {
        auto *out = reinterpret_cast<int16_t *>(data);
        const qint64 frames = max / qint64(2 * m_channels);
        for (qint64 f = 0; f < frames; ++f) {
            const float s = std::clamp(source.next(), -1.f, 1.f);
            const int16_t v = int16_t(std::lrintf(s * 32767.f));
            for (int c = 0; c < m_channels; ++c) {
                const bool on = channels == Channels::Both || m_channels == 1 || (channels == Channels::Left ? c == 0 : c == 1);
                out[f * m_channels + c] = on ? v : 0;
            }
        }
        return frames * 2 * m_channels;
    }

private:
    int m_channels;
};

// The device of the system named so (its description), "@default" for the system's. One that is not there is none: a test signal meant for
// an output that was pulled out is not played on the speakers instead
inline QAudioDevice output(const QString &name)
{
    if (name.isEmpty() || name == QLatin1String("@default")) return QMediaDevices::defaultAudioOutput();
    for (const auto &d : QMediaDevices::audioOutputs())
        if (d.description() == name) return d;
    return {};
}

class Player : public QObject
{
public:
    explicit Player(QObject *parent = nullptr) : QObject(parent) {}
    ~Player() override { stop(); }
    bool playing() const { return m_sink != nullptr; }
    // Plays on the device; false if it cannot be opened (the reason is in `error`)
    bool start(const QString &deviceName, Signal signal, double frequency, double gainDb, Channels channels)
    {
        stop();
        const QAudioDevice dev = output(deviceName);
        if (dev.isNull()) { error = QObject::tr("\"%1\" is not there").arg(deviceName); return false; }
        QAudioFormat f = dev.preferredFormat();
        f.setSampleFormat(QAudioFormat::Int16);
        if (!dev.isFormatSupported(f)) { error = QObject::tr("%1: no 16-bit format").arg(dev.description()); return false; }
        m_stream = new Stream(f.sampleRate(), f.channelCount(), this);
        configure(signal, frequency, gainDb, channels);
        m_sink = new QAudioSink(dev, f, this);
        m_sink->start(m_stream);
        if (m_sink->error() != QAudio::NoError) { error = QObject::tr("%1: the output did not open").arg(dev.description()); stop(); return false; }
        error.clear();
        return true;
    }
    void configure(Signal signal, double frequency, double gainDb, Channels channels)
    {
        if (!m_stream) return;
        m_stream->source.signal = signal;
        m_stream->source.frequency = std::clamp(frequency, 20.0, 20000.0);
        m_stream->source.gain = std::pow(10.0, std::min(gainDb, 0.0) / 20.0); // never above full scale
        m_stream->channels = channels;
    }
    void stop()
    {
        if (m_sink) { m_sink->stop(); delete m_sink; m_sink = nullptr; }
        delete m_stream;
        m_stream = nullptr;
    }
    QString error;

private:
    QAudioSink *m_sink = nullptr;
    Stream *m_stream = nullptr;
};
} // namespace pxs::devicemanager::audiogen
