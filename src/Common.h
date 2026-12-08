// A line of the Log.
#pragma once
#include "EventLog.h"

// A line of the Log, formatted only when its channel is shown
template <typename Make>
inline void logEvent(int channel, Make &&message)
{
    if (EventLog::instance().wants(channel)) EventLog::instance().append(channel, message());
}
