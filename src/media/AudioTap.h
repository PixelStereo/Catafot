// A microphone or line input read as mono floats, whatever format the system offers. The device named, or nothing: one that is not there
// is said, never replaced by the system's default (a timecode read from the wrong input looks right and is not).
#pragma once
#include <QAudioDevice>
#include <QAudioSource>
#include <QMediaDevices>
#include <QObject>
#include <algorithm>
#include <cstring>
#include <functional>
#include <vector>

namespace pxs::devicemanager {

class AudioTap : public QObject
{
public:
    // The input of the system named so (its description); "@default": the system's. Null: none
    static QAudioDevice input(const QString &name)
    {
        if (name.isEmpty() || name == QLatin1String("@default")) return QMediaDevices::defaultAudioInput();
        for (const auto &x : QMediaDevices::audioInputs())
            if (x.description() == name) return x;
        return {};
    }

    explicit AudioTap(const QString &device, QObject *parent = nullptr) : QObject(parent)
    {
        const QAudioDevice d = input(device);
        if (d.isNull()) { m_error = QObject::tr("\"%1\" is not there").arg(device); return; }
        m_format = d.preferredFormat();
        m_source = new QAudioSource(d, m_format, this);
        if ((m_io = m_source->start())) connect(m_io, &QIODevice::readyRead, this, [this] { read(); });
        else m_error = QObject::tr("%1 did not open").arg(d.description());
    }
    bool ok() const { return m_io != nullptr; }
    QString error() const { return m_error; }
    int sampleRate() const { return m_format.sampleRate() > 0 ? m_format.sampleRate() : 48000; }
    void setCallback(std::function<void(const float *, size_t)> cb) { m_cb = std::move(cb); }

private:
    void read()
    {
        const QByteArray b = m_io->readAll();
        const int channels = std::max(1, m_format.channelCount()), width = std::max(1, m_format.bytesPerSample());
        const size_t frames = size_t(b.size()) / size_t(channels * width);
        m_buf.resize(frames);
        for (size_t i = 0; i < frames; ++i) {
            const char *p = b.constData() + i * size_t(channels * width);
            switch (m_format.sampleFormat()) {
            case QAudioFormat::Float: std::memcpy(&m_buf[i], p, sizeof(float)); break;
            case QAudioFormat::Int16: { qint16 v; std::memcpy(&v, p, 2); m_buf[i] = float(v) / 32768.f; break; }
            case QAudioFormat::Int32: { qint32 v; std::memcpy(&v, p, 4); m_buf[i] = float(v) / 2147483648.f; break; }
            case QAudioFormat::UInt8: m_buf[i] = (float(*reinterpret_cast<const quint8 *>(p)) - 128.f) / 128.f; break;
            default: m_buf[i] = 0;
            }
        }
        if (m_cb) m_cb(m_buf.data(), frames);
    }
    QAudioFormat m_format;
    QAudioSource *m_source = nullptr;
    QIODevice *m_io = nullptr;
    QString m_error;
    std::vector<float> m_buf;
    std::function<void(const float *, size_t)> m_cb;
};

} // namespace pxs::devicemanager
