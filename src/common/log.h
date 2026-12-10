#pragma once
// Minimal file logger -> %ProgramData%\HowdyForWindows\logs\<name>.log (rotated at 1 MiB).
// Never log passwords, embeddings or frames.
namespace howdy::log {
void init(const char* name);
void write(const char* level, const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
}  // namespace howdy::log

#define HLOG_INFO(...) ::howdy::log::write("INFO", __VA_ARGS__)
#define HLOG_WARN(...) ::howdy::log::write("WARN", __VA_ARGS__)
#define HLOG_ERROR(...) ::howdy::log::write("ERROR", __VA_ARGS__)
