// ATC over NDI: a small picture with the timecode burned in, each frame carrying it in NDI's timecode field.
// The NDI library is loaded when first asked for (the NDI Runtime, ndi.video), so building needs no SDK.
#pragma once
#include <pxs/Timecode.h>

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFont>
#include <QImage>
#include <QLibrary>
#include <QPainter>
#include <atomic>
#include <climits>
#include <cmath>
#include <functional>
#include <thread>

namespace ndi {
// As Processing.NDI.structs.h and Send.h (SDK 5 and 6)
struct SendCreate { const char *name, *groups; bool clockVideo, clockAudio; };
struct VideoFrame {
    int xres, yres, fourCC, rateN, rateD;
    float aspect;
    int format;
    int64_t timecode; // 100 ns from midnight
    uint8_t *data;
    int stride;
    const char *metadata;
    int64_t timestamp;
};
struct Lib {
    void *(*create)(const SendCreate *) = nullptr;
    void (*destroy)(void *) = nullptr;
    void (*send)(void *, const VideoFrame *) = nullptr;
    bool ok = false;
};

inline const Lib &lib()
{
    static const Lib l = [] {
        Lib l;
#if defined(Q_OS_WIN)
        const QString name = QStringLiteral("Processing.NDI.Lib.x64.dll");
        QStringList paths{QStringLiteral("C:/Program Files/NDI/NDI 6 Runtime/v6/") + name, name};
#elif defined(Q_OS_MACOS)
        const QString name = QStringLiteral("libndi.dylib");
        QStringList paths{QCoreApplication::applicationDirPath() + QStringLiteral("/../Frameworks/") + name, QStringLiteral("/usr/local/lib/") + name};
#else
        const QString name = QStringLiteral("libndi.so.6");
        QStringList paths{name};
#endif
        const QString runtime = qEnvironmentVariable("NDI_RUNTIME_DIR_V6");
        if (!runtime.isEmpty()) paths.prepend(QDir(runtime).filePath(name));
        static QLibrary q;
        for (const QString &path : paths) {
            q.setFileName(path);
            if (q.load()) break;
        }
        if (!q.isLoaded()) return l;
        const auto initialize = reinterpret_cast<bool (*)()>(q.resolve("NDIlib_initialize"));
        l.create = reinterpret_cast<decltype(l.create)>(q.resolve("NDIlib_send_create"));
        l.destroy = reinterpret_cast<decltype(l.destroy)>(q.resolve("NDIlib_send_destroy"));
        l.send = reinterpret_cast<decltype(l.send)>(q.resolve("NDIlib_send_send_video_v2"));
        l.ok = initialize && l.create && l.destroy && l.send && initialize();
        return l;
    }();
    return l;
}
} // namespace ndi

// The picture of both ATC outputs (NDI, OMT): the timecode burned in
inline QFont atcFont()
{
    QFont font;
    font.setFamilies({QStringLiteral("Menlo"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
    font.setPixelSize(72);
    return font;
}
inline void drawAtc(QImage &picture, const QFont &font, const Timecode &tc)
{
    picture.fill(Qt::black);
    QPainter p(&picture);
    p.setPen(Qt::white);
    p.setFont(font);
    p.drawText(picture.rect(), Qt::AlignCenter, tc.toString());
}

// One NDI source sending a clock's timecode, from a thread of its own (NDI paces it at the frame rate)
class NdiAtc
{
public:
    using Reading = std::function<TcReading()>;
    NdiAtc(const QString &name, Reading read) : m_name(name), m_read(std::move(read))
    {
        if (ndi::lib().ok) m_thread = std::thread([this] { run(); });
    }
    ~NdiAtc()
    {
        m_stop = true;
        if (m_thread.joinable()) m_thread.join();
    }
    QString name() const { return m_name; }
    QString status() const
    {
        return ndi::lib().ok ? QStringLiteral("NDI source \"%1\"").arg(m_name) : QStringLiteral("NDI library not found (ndi.video)");
    }

private:
    void run()
    {
        const QByteArray name = m_name.toUtf8();
        const ndi::SendCreate create{name.constData(), nullptr, true, false};
        void *send = ndi::lib().create(&create);
        if (!send) return;
        QImage picture(640, 360, QImage::Format_ARGB32); // BGRA in memory
        const QFont font = atcFont();
        TcSequence sequence; // one frame after the other while the clock runs, whatever the jitter of its reading
        while (!m_stop) {
            const TcReading r = m_read();
            Timecode tc = Timecode::fromFrames(int64_t(std::floor(r.frames + 1e-6)), r.rate);
            if (r.running) tc = sequence.next(tc).value_or(tc);
            else sequence.reset();
            drawAtc(picture, font, tc);
            ndi::VideoFrame v{};
            v.xres = picture.width();
            v.yres = picture.height();
            v.fourCC = 'B' | 'G' << 8 | 'R' << 16 | 'A' << 24;
            v.rateN = r.rate == TcRate::Fps2997Df ? 30000 : Timecode::nominalFps(r.rate);
            v.rateD = r.rate == TcRate::Fps2997Df ? 1001 : 1;
            v.aspect = 16.f / 9.f;
            v.format = 1; // progressive
            v.timecode = int64_t(std::llround(tc.toSeconds() * 1e7));
            v.data = picture.bits();
            v.stride = int(picture.bytesPerLine());
            ndi::lib().send(send, &v);
        }
        ndi::lib().destroy(send);
    }
    QString m_name;
    Reading m_read;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};
