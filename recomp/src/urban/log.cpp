#include "urban/log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#if defined(__SWITCH__)
// v4: open/write/close for the async-signal-safe crash line (no stdio).
#include <fcntl.h>
#include <unistd.h>
#endif

namespace urban::log
{
    namespace
    {
        std::atomic<uint32_t> g_traceMask{0};
        std::mutex g_writeMutex;
        const auto g_start = std::chrono::steady_clock::now();
#if defined(__SWITCH__)
        // v2: file mirror of every log line (sdmc:/switch/urban-reign/urban.log).
        std::FILE *g_switchLogFile = nullptr;
        // v3: path of that file, so a crash handler can reopen it in append mode.
        std::string g_switchLogPath;
#endif

        struct NamedCategory
        {
            Category category;
            std::string_view name;
        };

        constexpr NamedCategory kCategories[] = {
            {Category::Boot, "BOOT"}, {Category::Loader, "LOADER"}, {Category::File, "FILE"},
            {Category::Ee, "EE"}, {Category::Iop, "IOP"}, {Category::Gs, "GS"},
            {Category::Vu, "VU"}, {Category::Spu2, "SPU2"}, {Category::Input, "INPUT"},
            {Category::Game, "GAME"}, {Category::Hook, "HOOK"}, {Category::Run, "RUN"},
        };
    }

    std::string_view name(Category category)
    {
        for (const auto &entry : kCategories)
        {
            if (entry.category == category)
            {
                return entry.name;
            }
        }
        return "?";
    }

    void configureFromEnvironment()
    {
        const char *value = std::getenv("URBAN_TRACE");
        if (!value)
        {
            return;
        }
        uint32_t mask = 0;
        std::string_view list(value);
        while (!list.empty())
        {
            const size_t comma = list.find(',');
            const std::string_view token = list.substr(0, comma);
            for (const auto &entry : kCategories)
            {
                if (token == entry.name || token == "ALL")
                {
                    mask |= static_cast<uint32_t>(entry.category);
                }
            }
            list = comma == std::string_view::npos ? std::string_view() : list.substr(comma + 1);
        }
        g_traceMask.store(mask);
    }

    void setTraceMask(uint32_t mask)
    {
        g_traceMask.store(mask);
    }

    bool traceEnabled(Category category)
    {
        return (g_traceMask.load(std::memory_order_relaxed) & static_cast<uint32_t>(category)) != 0u;
    }

    double elapsedSeconds()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
    }

    void write(Category category, Level level, std::string_view message)
    {
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
        const char *prefix = level == Level::Error ? " ERROR" : level == Level::Warn ? " WARN" : "";
        std::lock_guard<std::mutex> lock(g_writeMutex);
        std::fprintf(level <= Level::Warn ? stderr : stdout, "[%9.4f][%.*s]%s %.*s\n", seconds,
                     static_cast<int>(name(category).size()), name(category).data(), prefix,
                     static_cast<int>(message.size()), message.data());
        std::fflush(level <= Level::Warn ? stderr : stdout);
#if defined(__SWITCH__)
        // v2: same line to urban.log on the SD card, flushed immediately so the
        // last milestone survives a crash (stdout/stderr go nowhere on Switch).
        if (g_switchLogFile)
        {
            std::fprintf(g_switchLogFile, "[%9.4f][%.*s]%s %.*s\n", seconds,
                         static_cast<int>(name(category).size()), name(category).data(), prefix,
                         static_cast<int>(message.size()), message.data());
            // rt54 missao2/ms: Info bufferizado (flush 250ms),
            // Warn/Error imediato+fsync. Log completo mantido;
            // risco declarado: morte instantanea perde <250ms
            // de Info (crash line segue fsync).
            static double lastFlush = 0;
            if (level <= Level::Warn || seconds - lastFlush >= 0.25)
            {
                std::fflush(g_switchLogFile);
                lastFlush = seconds;
                if (level <= Level::Warn)
                    ::fsync(::fileno(g_switchLogFile));
            }
        }
#endif
    }

#if defined(__SWITCH__)
    void openSwitchLogFile(const char *path)
    {
        if (!path || !*path || g_switchLogFile)
            return;
        g_switchLogPath = path;
        g_switchLogFile = std::fopen(path, "w");
        if (!g_switchLogFile)
            return;
        std::fprintf(g_switchLogFile, "[%9.4f][BOOT] urban v30.1 switch log opened: %s\n", 0.0, path);
        std::fflush(g_switchLogFile);
    }

    void appendCrashLine(const char *message)
    {
        if (!message || !*message)
            return;
        // v4: async-signal-safe — raw open/write/close on a stack buffer only.
        // The v3 version used fopen/fprintf/fclose (malloc + stdio locks), which
        // can fail or fault inside a signal handler, silencing the crash line
        // exactly when it is needed most (e.g. heap corruption or a fault on a
        // smashed stack). Reading g_switchLogPath allocates nothing: the path
        // is set once at startup; c_str() is just a pointer read.
        const char *path = g_switchLogPath.empty() ? "sdmc:/switch/urban-reign/urban.log" : g_switchLogPath.c_str();
        char line[256];
        const int length = std::snprintf(line, sizeof(line), "[%9.4f][CRASH] %s\n", elapsedSeconds(), message);
        if (length <= 0)
            return;
        const size_t total = static_cast<size_t>(length) < sizeof(line) ? static_cast<size_t>(length) : sizeof(line) - 1;
        const int fd = ::open(path, O_WRONLY | O_APPEND | O_CREAT, 0644);
        if (fd < 0)
            return;
        size_t written = 0;
        while (written < total)
        {
            const ssize_t n = ::write(fd, line + written, total - written);
            if (n <= 0)
                break;
            written += static_cast<size_t>(n);
        }
        ::fsync(fd);  // rt28: linha de crash sobrevive ao SD
        ::close(fd);
    }

    void writeStageFile(const char *message)
    {
        if (!message || !*message)
            return;
        // rt28: sobrescreve stage.txt (mesma pasta do log)
        // com fflush+fsync; arquivo pequeno, chamador 1s.
        std::string path = g_switchLogPath.empty()
            ? "sdmc:/switch/urban-reign/stage.txt"
            : g_switchLogPath;
        const size_t slash = path.find_last_of('/');
        if (!g_switchLogPath.empty() && slash != std::string::npos)
            path = path.substr(0, slash + 1) + "stage.txt";
        const int fd = ::open(path.c_str(),
                              O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0)
            return;
        char line[512];
        const int length = std::snprintf(
            line, sizeof(line), "[%9.4f][STAGE] %s\n",
            elapsedSeconds(), message);
        if (length > 0)
        {
            const size_t total = static_cast<size_t>(length) <
                    sizeof(line)
                ? static_cast<size_t>(length)
                : sizeof(line) - 1;
            size_t written = 0;
            while (written < total)
            {
                const ssize_t n =
                    ::write(fd, line + written, total - written);
                if (n <= 0)
                    break;
                written += static_cast<size_t>(n);
            }
            /* rt54 stage sem fsync (missao2/ms) */
        }
        ::close(fd);
    }
#endif
}
