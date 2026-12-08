// Every MIDI message from a line of text, and a MIDI message as text for the Log.
//
//   note N · off N · cc N · pc · bend · pressure · poly N        (channel messages, on each of the channels given)
//   mtc · songpos · songselect · tune · clock · start · continue · stop · sensing · reset
//   sysex F0 … F7 · raw 90 3C 64                                  (bytes in hexadecimal)
// `$` stands for the value of the moment; "cc 74" uses it by itself.
#pragma once
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <vector>

// A MIDI message as it is on the wire: its numbers (0-127, pitch bend 0-16383) and its bytes, nothing rescaled
inline QString midiText(const uint8_t *m, size_t n)
{
    if (!n) return QString();
    const int status = m[0], a = n > 1 ? m[1] : 0, b = n > 2 ? m[2] : 0;
    QString s;
    if (status < 0xF0) {
        s = QStringLiteral("ch %1 · ").arg((status & 15) + 1);
        switch (status & 0xF0) {
        case 0x80: s += QStringLiteral("note off %1 = %2").arg(a).arg(b); break;
        case 0x90: s += QStringLiteral("note on %1 = %2").arg(a).arg(b); break;
        case 0xA0: s += QStringLiteral("poly pressure %1 = %2").arg(a).arg(b); break;
        case 0xB0: s += QStringLiteral("CC %1 = %2").arg(a).arg(b); break;
        case 0xC0: s += QStringLiteral("program %1").arg(a); break;
        case 0xD0: s += QStringLiteral("pressure = %1").arg(a); break;
        case 0xE0: s += QStringLiteral("pitch bend = %1").arg(a | b << 7); break;
        }
    } else {
        switch (status) {
        case 0xF0: s = QStringLiteral("SysEx"); break;
        case 0xF1: s = QStringLiteral("MTC quarter frame %1 = %2").arg(a >> 4).arg(a & 15); break;
        case 0xF2: s = QStringLiteral("song position = %1").arg(a | b << 7); break;
        case 0xF3: s = QStringLiteral("song select = %1").arg(a); break;
        case 0xF6: s = QStringLiteral("tune request"); break;
        case 0xF8: s = QStringLiteral("clock"); break;
        case 0xFA: s = QStringLiteral("start"); break;
        case 0xFB: s = QStringLiteral("continue"); break;
        case 0xFC: s = QStringLiteral("stop"); break;
        case 0xFE: s = QStringLiteral("active sensing"); break;
        case 0xFF: s = QStringLiteral("reset"); break;
        default: s = QStringLiteral("system"); break;
        }
    }
    return s + QStringLiteral("  [%1]").arg(QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(m), qsizetype(n)).toHex(' ').toUpper()));
}

using MidiBytes = std::vector<uint8_t>;

// The messages a line stands for, with `value` for `$` and for the value of cc, pc, bend… Empty: not understood (`error` says why)
inline std::vector<MidiBytes> midiMessages(const QString &line, const std::vector<int> &channels, double value, QString *error = nullptr)
{
    const auto fail = [&](const QString &why) { if (error) *error = why; return std::vector<MidiBytes>(); };
    const QStringList words = line.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.isEmpty()) return fail(QStringLiteral("No message"));
    const QString kind = words.first().toLower();
    if (kind == QLatin1String("sysex") || kind == QLatin1String("raw")) {
        MidiBytes bytes;
        for (int i = 1; i < words.size(); ++i) {
            bool ok = false;
            const int byte = words[i] == QLatin1String("$") ? std::clamp(int(std::lround(value)), 0, 127) : words[i].toInt(&ok, 16);
            if (words[i] != QLatin1String("$") && (!ok || byte < 0 || byte > 255)) return fail(QStringLiteral("Not a byte: %1").arg(words[i]));
            bytes.push_back(uint8_t(byte));
        }
        if (bytes.empty()) return fail(QStringLiteral("No byte"));
        if (kind == QLatin1String("sysex")) {
            if (bytes.front() != 0xF0) bytes.insert(bytes.begin(), 0xF0);
            if (bytes.back() != 0xF7) bytes.push_back(0xF7);
        }
        return {bytes};
    }
    const int v = std::clamp(int(std::lround(value)), 0, 127), wide = std::clamp(int(std::lround(value)), 0, 16383);
    const uint8_t low = uint8_t(wide & 127), high = uint8_t(wide >> 7);
    const struct { const char *name; uint8_t status; } realtime[] = {{"tune", 0xF6}, {"clock", 0xF8}, {"start", 0xFA}, {"continue", 0xFB}, {"stop", 0xFC}, {"sensing", 0xFE}, {"reset", 0xFF}};
    for (const auto &r : realtime)
        if (kind == QLatin1String(r.name)) return {{r.status}};
    if (kind == QLatin1String("songpos")) return {{0xF2, low, high}};
    if (kind == QLatin1String("songselect")) return {{0xF3, uint8_t(v)}};
    if (kind == QLatin1String("mtc")) return {{0xF1, uint8_t(v)}};

    const bool numbered = kind == QLatin1String("note") || kind == QLatin1String("off") || kind == QLatin1String("cc") || kind == QLatin1String("poly");
    int number = 0;
    if (numbered) {
        bool ok = false;
        number = words.size() > 1 ? words[1].toInt(&ok) : 0;
        if (!ok || number < 0 || number > 127) return fail(QStringLiteral("%1 needs a number from 0 to 127").arg(kind));
    }
    MidiBytes m;
    if (kind == QLatin1String("note")) m = {0x90, uint8_t(number), uint8_t(v)};
    else if (kind == QLatin1String("off")) m = {0x80, uint8_t(number), uint8_t(v)};
    else if (kind == QLatin1String("poly")) m = {0xA0, uint8_t(number), uint8_t(v)};
    else if (kind == QLatin1String("cc")) m = {0xB0, uint8_t(number), uint8_t(v)};
    else if (kind == QLatin1String("pc")) m = {0xC0, uint8_t(v)};
    else if (kind == QLatin1String("pressure")) m = {0xD0, uint8_t(v)};
    else if (kind == QLatin1String("bend")) m = {0xE0, low, high};
    else return fail(QStringLiteral("Unknown message: %1").arg(kind));
    std::vector<MidiBytes> all;
    for (int c : channels) {
        MidiBytes one = m;
        one[0] = uint8_t(one[0] | (c - 1));
        all.push_back(one);
    }
    if (all.empty()) return fail(QStringLiteral("No channel"));
    return all;
}
