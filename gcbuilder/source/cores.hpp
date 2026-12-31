// Keeps the processor's cores awake while a game plays. See cores.cpp.
#pragma once

#include <string>

namespace cores {

// Until the process ends. Off, nothing changes.
void keep_awake(bool on, const char* device = "/dev/cpu_dma_latency");
// A line for the log about the time since the last call: how often the cores went into a deep sleep.
void log(const std::string& folder = "/sys/devices/system/cpu");

} // namespace cores
