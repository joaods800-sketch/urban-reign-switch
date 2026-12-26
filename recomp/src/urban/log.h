#pragma once

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>

namespace urban::log
{
    enum class Category : uint32_t
    {
        Boot = 1u << 0,
        Loader = 1u << 1,
        File = 1u << 2,
        Ee = 1u << 3,
        Iop = 1u << 4,
        Gs = 1u << 5,
        Vu = 1u << 6,
        Spu2 = 1u << 7,
        Input = 1u << 8,
        Game = 1u << 9,
        Hook = 1u << 10,
        // v7: main-loop heartbeat ("[RUN] heartbeat ...") — the Switch
        // diagnostics logger; a new bit so it never collides with a category.
        Run = 1u << 11,
    };

    enum class Level
    {
        Error,
        Warn,
        Info,
        Trace,
    };

    void configureFromEnvironment();
    void setTraceMask(uint32_t mask);
    bool traceEnabled(Category category);
    void write(Category category, Level level, std::string_view message);
#if defined(__SWITCH__)
    // v2: mirror every log line to a file on the SD card (urban.log next to the
    // .nro), flushed per line, so a crash still leaves the last milestone.
    void openSwitchLogFile(const char *path);
    // v3: append one line to that file from a crash handler. It opens the file
    // fresh in append mode and never touches the shared FILE* or the log mutex,
    // so it still works when the crash happened mid-write.
    void appendCrashLine(const char *message);
    // rt28 morte instantanea (log 390v crash sem stall/
    // excecao/[crash]): ultimo stage sobrescrito com
    // fflush+fsync (stage.txt ao lado do urban.log), p/ a
    // morte que nao vira sinal/terminate deixar onde estava.
    // Chamador espacado (watchdog 1s), nunca caminho quente.
    void writeStageFile(const char *message);
#endif
    // Seconds since the log started: the time stamp of every log line ("[  12.3456]").
    double elapsedSeconds();
    std::string_view name(Category category);
}

#define URBAN_LOG(cat, lvl, expr)                                                   \
    do                                                                             \
    {                                                                              \
        if ((lvl) != ::urban::log::Level::Trace || ::urban::log::traceEnabled(cat)) \
        {                                                                          \
            std::ostringstream urbanLogStream_;                                     \
            urbanLogStream_ << expr;                                                \
            ::urban::log::write((cat), (lvl), urbanLogStream_.str());                \
        }                                                                          \
    } while (0)

#define URBAN_INFO(cat, expr) URBAN_LOG(::urban::log::Category::cat, ::urban::log::Level::Info, expr)
#define URBAN_WARN(cat, expr) URBAN_LOG(::urban::log::Category::cat, ::urban::log::Level::Warn, expr)
#define URBAN_ERROR(cat, expr) URBAN_LOG(::urban::log::Category::cat, ::urban::log::Level::Error, expr)
#define URBAN_TRACE(cat, expr) URBAN_LOG(::urban::log::Category::cat, ::urban::log::Level::Trace, expr)
