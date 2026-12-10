// A line of the Log.
#pragma once
#include "EventLog.h"

// A line of the Log, formatted only when its channel is shown
template <typename Make>
inline void logEvent(int channel, Make &&message)
{
    if (EventLog::instance().wants(channel, QStringList())) EventLog::instance().append(channel, message());
}

// The same for what devices are known for: their names before the message
template <typename Make>
inline void logEvent(int channel, const QStringList &devices, Make &&message)
{
    EventLog &log = EventLog::instance();
    if (!log.wants(channel, devices)) return;
    log.append(channel, devices.isEmpty() ? message() : devices.join(QStringLiteral(", ")) + QStringLiteral(" · ") + message());
}
