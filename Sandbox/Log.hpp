#ifndef SANDBOX_LOG_HPP
#define SANDBOX_LOG_HPP
/**
 * @file Log.hpp
 * @brief The sandbox's one log sink: a printf-style line on standard error.
 *
 * The playground used to log through `SDL_Log`, which is SDL's own sink and format string
 * handling. Nothing else here needs SDL any more, so the two things that sink actually
 * provided are kept and the dependency is dropped: `printf` formatting (every call site
 * already passes a format string plus arguments) and a newline plus flush per line, which
 * is what makes a log readable while a process is still running.
 *
 * @section sandbox_log_why_not_a_framework Why not a logging framework
 *
 * `Elvavena`, `Euphemy`, `Lotte` and `Haruka` are libraries and none of them logs to a
 * sink of its own - the only precedent in the tree is a raw `std::cerr` in
 * `ElvFreelist.hpp`. A playground that wants to say what it loaded does not need levels,
 * categories or a configurable backend; it needs one line, now, on the stream the caller
 * is already watching. `docs/REUSE.md` calls this a finding rather than an omission: if a
 * second consumer ever appears, it moves up into `Elvavena` with its own tests, and this
 * header becomes a forwarding wrapper.
 *
 * @note `stderr`, not `stdout`: `Sandbox --headless` writes JSON and PNG artefacts and its
 *       script prints to `stdout`, so a log line there would corrupt a piped run.
 */
#include <cstdarg>
#include <cstdio>

namespace Sandbox {

/**
 * @brief Writes one formatted line to standard error.
 * @param format `printf` format string; the arguments follow as they would for `fprintf`.
 *
 * The line is terminated and flushed here rather than by the caller: a log that sits in a
 * buffer is the one thing a crashed process cannot tell you.
 */
inline void log(const char* format, ...)
{
	va_list arguments;
	va_start(arguments, format);
	std::vfprintf(stderr, format, arguments);
	va_end(arguments);
	std::fputc('\n', stderr);
	std::fflush(stderr);
}

/**
 * @brief Adapts @ref log to the callback shape a backend wants.
 * @param userData Ignored; every backend slot that takes a function pointer hands one over.
 * @param message Text to log, possibly null.
 *
 * `Lotte::Gfx::KaldiContextSettings::shaderCacheLog` is a `void(*)(void*, const char*)`, so
 * a plain `log` cannot be stored there; this is the one-line adapter that can.
 */
inline void logMessage(void* userData, const char* message)
{
	(void)userData;
	log("%s", message != nullptr ? message : "");
}

} // namespace Sandbox

#endif // SANDBOX_LOG_HPP
