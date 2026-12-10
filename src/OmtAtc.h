// ATC over OMT (Open Media Transport, MIT): the same picture as over NDI, each frame's timestamp carrying the timecode.
// libomt (and its codec libvmx beside it) is loaded when first asked for, so building needs neither.
#pragma once
#include "NdiAtc.h"

#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <chrono>

namespace omt {
// As libomt.h
struct MediaFrame {
    int type;
    int64_t timestamp; // 100 ns
    int codec;
    int width, height, stride;
    int flags;
    int rateN, rateD;
    float aspect;
    int colorSpace;
    int sampleRate, channels, samplesPerChannel;
    void *data;
    int dataLength;
    void *compressed;
    int compressedLength;
    void *metadata;
    int metadataLength;
};
struct Lib {
    void *(*create)(const char *, int) = nullptr;
    void (*destroy)(void *) = nullptr;
    int (*send)(void *, MediaFrame *) = nullptr;
    bool ok = false;
};

inline const Lib &lib()
{
    static const Lib l = [] {
        Lib l;
#if defined(Q_OS_WIN)
        const QString name = QStringLiteral("libomt.dll"), codec = QStringLiteral("libvmx.dll");
#elif defined(Q_OS_MACOS)
        const QString name = QStringLiteral("libomt.dylib"), codec = QStringLiteral("libvmx.dylib");
#else
        const QString name = QStringLiteral("libomt.so"), codec = QStringLiteral("libvmx.so");
#endif
        const QString app = QCoreApplication::applicationDirPath();
        QStringList dirs{app, app + QStringLiteral("/../Frameworks"), QStringLiteral("/usr/local/lib")};
        const QString env = qEnvironmentVariable("OMT_LIBRARY_DIR");
        if (!env.isEmpty()) dirs.prepend(env);
        static QLibrary vmx, q;
        for (const QString &dir : dirs) {
            const QString path = QDir(dir).filePath(name);
            if (!QFileInfo::exists(path)) continue;
            vmx.setFileName(QDir(dir).filePath(codec)); // libomt looks for it already loaded
            vmx.setLoadHints(QLibrary::ExportExternalSymbolsHint);
            vmx.load();
            q.setFileName(path);
            if (q.load()) break;
        }
        if (!q.isLoaded()) return l;
        l.create = reinterpret_cast<decltype(l.create)>(q.resolve("omt_send_create"));
        l.destroy = reinterpret_cast<decltype(l.destroy)>(q.resolve("omt_send_destroy"));
        l.send = reinterpret_cast<decltype(l.send)>(q.resolve("omt_send"));
        l.ok = l.create && l.destroy && l.send;
        return l;
    }();
    return l;
}
} // namespace omt

// One OMT source sending a clock's timecode, from a thread of its own, paced here at the frame rate
class OmtAtc
{
public:
    using Reading = std::function<TcReading()>;
    OmtAtc(const QString &name, Reading read) : m_name(name), m_read(std::move(read))
    {
        if (omt::lib().ok && discovery()) m_thread = std::thread([this] { run(); });
    }
    ~OmtAtc()
    {
        m_stop = true;
        if (m_thread.joinable()) m_thread.join();
    }
    QString status() const
    {
        if (!discovery()) return QStringLiteral("OMT needs the Avahi service (avahi-daemon), which is not running");
        return omt::lib().ok ? QStringLiteral("OMT source \"%1\"").arg(m_name) : QStringLiteral("OMT library not found (openmediatransport.org)");
    }

private:
    // On Linux libomt announces its sources through Avahi, and ends the program when it is not running
    static bool discovery()
    {
#if defined(Q_OS_LINUX)
        return QFileInfo::exists(QStringLiteral("/run/avahi-daemon/socket")) || QFileInfo::exists(QStringLiteral("/var/run/avahi-daemon/socket"));
#else
        return true;
#endif
    }
    void run()
    {
        void *send = omt::lib().create(m_name.toUtf8().constData(), 0); // 0: the default quality
        if (!send) return;
        QImage picture(640, 360, QImage::Format_ARGB32);
        const QFont font = atcFont();
        TcSequence sequence;
        auto next = std::chrono::steady_clock::now();
        while (!m_stop) {
            const TcReading r = m_read();
            Timecode tc = Timecode::fromFrames(int64_t(std::floor(r.frames + 1e-6)), r.rate);
            if (r.running) tc = sequence.next(tc).value_or(tc);
            else sequence.reset();
            drawAtc(picture, font, tc);
            omt::MediaFrame m{};
            m.type = 2;           // video
            m.codec = 0x41524742; // BGRA
            m.timestamp = int64_t(std::llround(tc.toSeconds() * 1e7));
            m.width = picture.width();
            m.height = picture.height();
            m.stride = int(picture.bytesPerLine());
            m.rateN = r.rate == TcRate::Fps2997Df ? 30000 : Timecode::nominalFps(r.rate);
            m.rateD = r.rate == TcRate::Fps2997Df ? 1001 : 1;
            m.aspect = 16.f / 9.f;
            m.colorSpace = 709;
            m.data = picture.bits();
            m.dataLength = int(picture.sizeInBytes());
            omt::lib().send(send, &m);
            next += std::chrono::nanoseconds(int64_t(1e9 * m.rateD / m.rateN));
            std::this_thread::sleep_until(next);
        }
        omt::lib().destroy(send);
    }
    QString m_name;
    Reading m_read;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};
