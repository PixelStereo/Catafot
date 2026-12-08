// Every MIDI message and every OSC type from a line of text, and a MIDI message as text for the Log.
//
// MIDI: note N · off N · cc N · pc · bend · pressure · poly N        (channel messages, on each channel of "1,3,5-8" or "all")
//       mtc · songpos · songselect · tune · clock · start · continue · stop · sensing · reset
//       sysex F0 … F7 · raw 90 3C 64                                  (bytes in hexadecimal)
// OSC arguments, separated by spaces: i:1 h:1 f:0.5 d:0.5 s:text S:symbol b:0AFF t:now c:a r:RRGGBBAA m:00903C64 T F N I [ ]
//       without a type: a whole number is i, a number f, true and false T and F, anything else s ("two words" in quotes)
// `$` stands for the value of the moment (a timeline going from one value to another): "cc 74" uses it by itself, OSC "f:$".
#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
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

// "1,3,5-8" or "all" (empty: channel 1)
inline std::vector<int> midiChannels(const QString &text)
{
    std::vector<int> channels;
    if (text.trimmed().compare(QLatin1String("all"), Qt::CaseInsensitive) == 0)
        for (int c = 1; c <= 16; ++c) channels.push_back(c);
    else
        for (const QString &part : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QStringList range = part.split(QLatin1Char('-'));
            const int from = range.first().trimmed().toInt(), to = range.last().trimmed().toInt();
            for (int c = std::max(1, from); c <= std::min(16, to); ++c) channels.push_back(c);
        }
    if (channels.empty() && text.trimmed().isEmpty()) channels.push_back(1);
    return channels;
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

// An OSC message; `shown` gets its type tags and arguments for the Log. Empty: not understood (`error` says why)
inline QByteArray oscPacket(const QString &line, double value, QString *shown = nullptr, QString *error = nullptr)
{
    const auto fail = [&](const QString &why) { if (error) *error = why; return QByteArray(); };
    QStringList words;
    QList<bool> quoted;
    for (int i = 0; i < line.size();) {
        if (line[i].isSpace()) { ++i; continue; }
        QString word;
        bool inQuotes = false, wasQuoted = false;
        while (i < line.size() && (inQuotes || !line[i].isSpace())) {
            if (line[i] == QLatin1Char('"')) { inQuotes = !inQuotes; wasQuoted = true; }
            else word += line[i];
            ++i;
        }
        words << word;
        quoted << wasQuoted;
    }
    if (words.isEmpty() || !words.first().startsWith(QLatin1Char('/'))) return fail(QStringLiteral("An OSC message starts with /"));

    const auto string = [](const QByteArray &s) {
        QByteArray out = s;
        out.append(4 - int(s.size() % 4), '\0');
        return out;
    };
    const auto big = [](auto v) {
        const auto be = qToBigEndian(v);
        return QByteArray(reinterpret_cast<const char *>(&be), sizeof be);
    };
    const auto bits32 = [](float f) { quint32 u; std::memcpy(&u, &f, 4); return u; };
    const auto bits64 = [](double d) { quint64 u; std::memcpy(&u, &d, 8); return u; };

    QByteArray tags(",");
    QByteArray data;
    for (int i = 1; i < words.size(); ++i) {
        QString word = words[i], type;
        if (!quoted[i] && word.size() >= 2 && word[1] == QLatin1Char(':') && QStringLiteral("ihfdsSbtcrm").contains(word[0])) {
            type = word.left(1);
            word = word.mid(2);
        } else if (!quoted[i] && word.size() == 1 && QStringLiteral("TFNI[]").contains(word[0])) {
            tags += char(word[0].toLatin1());
            continue;
        } else if (!quoted[i] && (word == QLatin1String("true") || word == QLatin1String("false"))) {
            tags += word == QLatin1String("true") ? 'T' : 'F';
            continue;
        }
        const bool now = !quoted[i] && word == QLatin1String("$");
        bool isInt = false, isNumber = false;
        const qlonglong whole = word.toLongLong(&isInt);
        const double number = word.toDouble(&isNumber);
        if (type.isEmpty()) type = quoted[i] ? QStringLiteral("s") : now ? QStringLiteral("f") : isInt ? QStringLiteral("i") : isNumber ? QStringLiteral("f") : QStringLiteral("s");
        const char t = type[0].toLatin1();
        tags += t;
        if (QByteArray("ihfd").contains(t) && !now && !isNumber) return fail(QStringLiteral("Not a number: %1").arg(word));
        switch (t) {
        case 'i': data += big(qint32(now ? std::lround(value) : isInt ? whole : std::lround(number))); break;
        case 'h': data += big(qint64(now ? std::llround(value) : isInt ? whole : std::llround(number))); break;
        case 'f': data += big(bits32(float(now ? value : number))); break;
        case 'd': data += big(bits64(now ? value : number)); break;
        case 's':
        case 'S': data += string((now ? QString::number(value) : word).toUtf8()); break;
        case 'b': {
            const QByteArray blob = QByteArray::fromHex(word.toLatin1());
            data += big(qint32(blob.size())) + blob;
            if (blob.size() % 4) data.append(4 - int(blob.size() % 4), '\0');
            break;
        }
        case 't': {
            quint64 time = word.toULongLong();
            if (word == QLatin1String("now")) { // NTP: seconds since 1900, then the fraction
                const qint64 ms = QDateTime::currentMSecsSinceEpoch();
                time = quint64(ms / 1000 + 2208988800LL) << 32 | quint64((ms % 1000) * 4294967296.0 / 1000.0);
            }
            data += big(time);
            break;
        }
        case 'c': data += big(qint32(word.isEmpty() ? 0 : word.toUtf8()[0])); break;
        case 'r':
        case 'm': {
            bool ok = false;
            const quint32 u = word.toUInt(&ok, 16);
            if (!ok) return fail(QStringLiteral("%1: expects 8 hexadecimal digits").arg(type));
            data += big(u);
            break;
        }
        }
    }
    if (shown) *shown = QStringLiteral("%1 %2 %3").arg(words.first(), QString::fromLatin1(tags), words.mid(1).join(QLatin1Char(' ')).replace(QLatin1Char('$'), QString::number(value)));
    return string(words.first().toUtf8()) + string(tags) + data;
}
