// What the pages and the timecode share: a line of the Log, and an audio input.
#pragma once
#include "EventLog.h"

#include <QAudioDevice>
#include <QAudioSource>
#include <QMediaDevices>
#include <QObject>
#include <algorithm>
#include <cstring>
#include <functional>
#include <vector>

// One line of the Log panel (a channel nobody looks at is not even formatted)
inline void logEvent(int channel, const std::function<QString()> &line)
{
    if (EventLog::instance().wants(channel)) EventLog::instance().append(channel, line());
}

// A microphone or line input read as mono floats, whatever format the system offers
class AudioTap : public QObject
{
public:
    AudioTap(const QString &device, QObject *parent = nullptr) : QObject(parent)
    {
        QAudioDevice d = QMediaDevices::defaultAudioInput();
        for (const auto &x : QMediaDevices::audioInputs())
            if (x.description() == device) d = x;
        m_format = d.preferredFormat();
        m_source = new QAudioSource(d, m_format, this);
        if ((m_io = m_source->start())) connect(m_io, &QIODevice::readyRead, this, [this] { read(); });
    }
    int sampleRate() const { return m_format.sampleRate(); }
    void setCallback(std::function<void(const float *, size_t)> cb) { m_cb = std::move(cb); }

private:
    void read()
    {
        const QByteArray b = m_io->readAll();
        const int channels = std::max(1, m_format.channelCount()), width = m_format.bytesPerSample();
        const size_t frames = size_t(b.size()) / size_t(channels * width);
        m_buf.resize(frames);
        for (size_t i = 0; i < frames; ++i) {
            const char *p = b.constData() + i * size_t(channels * width);
            switch (m_format.sampleFormat()) {
            case QAudioFormat::Float: memcpy(&m_buf[i], p, sizeof(float)); break;
            case QAudioFormat::Int16: m_buf[i] = float(*reinterpret_cast<const qint16 *>(p)) / 32768.f; break;
            case QAudioFormat::Int32: m_buf[i] = float(*reinterpret_cast<const qint32 *>(p)) / 2147483648.f; break;
            case QAudioFormat::UInt8: m_buf[i] = (float(*reinterpret_cast<const quint8 *>(p)) - 128.f) / 128.f; break;
            default: m_buf[i] = 0;
            }
        }
        if (m_cb) m_cb(m_buf.data(), frames);
    }
    QAudioFormat m_format;
    QAudioSource *m_source = nullptr;
    QIODevice *m_io = nullptr;
    std::vector<float> m_buf;
    std::function<void(const float *, size_t)> m_cb;
};
