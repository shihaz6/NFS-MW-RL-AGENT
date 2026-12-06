// Thread-safe append-only log file (nfsrl.log next to speed.exe).
// Used for events only (load, verdict, hook, connections, state changes),
// never per frame.
#pragma once
#include <string>

namespace nfsrl {

void log_open(const std::wstring& path);
void log_close();
// Timestamped printf-style line. No-op if the log is not open.
void log_line(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
// Same, but gives up instead of waiting if another thread holds the log lock
// (for DLL_PROCESS_DETACH at process exit, where that thread may be gone).
void log_line_nowait(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

}  // namespace nfsrl
