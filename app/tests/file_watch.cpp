#include "file_watch.hpp"

#include <cstdarg>
#include <cstddef>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <vector>

// <fcntl.h> and <sys/stat.h> are not included: their declarations would not fit the definitions below.

namespace {

struct Watched {
    std::mutex mutex;
    std::string folder;
    std::vector<std::string> names;
    std::vector<std::string> opened;
};

Watched& watched()
{
    static Watched* const instance = new Watched; // used until the very end of the process
    return *instance;
}

void note(const char* name, bool isOpened = false)
{
    if (!name)
        return;
    Watched& watch = watched();
    const std::scoped_lock lock(watch.mutex);
    if (!watch.folder.empty() && std::string_view(name).find(watch.folder) != std::string_view::npos)
        (isOpened ? watch.opened : watch.names).emplace_back(name);
}

template <class Function>
Function* real(const char* name)
{
    return reinterpret_cast<Function*>(::dlsym(RTLD_NEXT, name));
}

} // namespace

extern "C" {

#define CLIP_WATCH_OPEN(function)                                                                                       \
    int function(const char* name, int flags, ...)                                                                      \
    {                                                                                                                   \
        note(name, true);                                                                                               \
        va_list rest;                                                                                                   \
        va_start(rest, flags);                                                                                          \
        const unsigned mode = va_arg(rest, unsigned);                                                                   \
        va_end(rest);                                                                                                   \
        static const auto next = real<int(const char*, int, ...)>(#function);                                           \
        return next(name, flags, mode);                                                                                 \
    }
#define CLIP_WATCH_OPENAT(function)                                                                                     \
    int function(int folder, const char* name, int flags, ...)                                                          \
    {                                                                                                                   \
        note(name, true);                                                                                               \
        va_list rest;                                                                                                   \
        va_start(rest, flags);                                                                                          \
        const unsigned mode = va_arg(rest, unsigned);                                                                   \
        va_end(rest);                                                                                                   \
        static const auto next = real<int(int, const char*, int, ...)>(#function);                                      \
        return next(folder, name, flags, mode);                                                                         \
    }
#define CLIP_WATCH_STAT(function)                                                                                       \
    int function(const char* name, void* info)                                                                          \
    {                                                                                                                   \
        note(name);                                                                                                     \
        static const auto next = real<int(const char*, void*)>(#function);                                              \
        return next(name, info);                                                                                        \
    }
#define CLIP_WATCH_STATAT(function)                                                                                     \
    int function(int folder, const char* name, void* info, int flags)                                                   \
    {                                                                                                                   \
        note(name);                                                                                                     \
        static const auto next = real<int(int, const char*, void*, int)>(#function);                                    \
        return next(folder, name, info, flags);                                                                         \
    }

#define CLIP_WATCH_FOPEN(function)                                                                                      \
    FILE* function(const char* name, const char* mode)                                                                  \
    {                                                                                                                   \
        note(name, true);                                                                                               \
        static const auto next = real<FILE*(const char*, const char*)>(#function);                                      \
        return next(name, mode);                                                                                        \
    }

CLIP_WATCH_FOPEN(fopen)
CLIP_WATCH_FOPEN(fopen64)
CLIP_WATCH_OPEN(open)
CLIP_WATCH_OPEN(open64)
CLIP_WATCH_OPENAT(openat)
CLIP_WATCH_OPENAT(openat64)
CLIP_WATCH_STAT(stat)
CLIP_WATCH_STAT(stat64)
CLIP_WATCH_STAT(lstat)
CLIP_WATCH_STAT(lstat64)
CLIP_WATCH_STATAT(fstatat)
CLIP_WATCH_STATAT(fstatat64)

int statx(int folder, const char* name, int flags, unsigned mask, void* info)
{
    note(name);
    static const auto next = real<int(int, const char*, int, unsigned, void*)>("statx");
    return next(folder, name, flags, mask, info);
}
void* opendir(const char* name)
{
    note(name, true);
    static const auto next = real<void*(const char*)>("opendir");
    return next(name);
}
int access(const char* name, int mode)
{
    note(name);
    static const auto next = real<int(const char*, int)>("access");
    return next(name, mode);
}
int faccessat(int folder, const char* name, int mode, int flags)
{
    note(name);
    static const auto next = real<int(int, const char*, int, int)>("faccessat");
    return next(folder, name, mode, flags);
}

} // extern "C"

namespace clip::test {

FileWatch::FileWatch(const QString& folder)
{
    const std::scoped_lock lock(watched().mutex);
    watched().folder = folder.toStdString();
    watched().names.clear();
    watched().opened.clear();
}

FileWatch::~FileWatch()
{
    const std::scoped_lock lock(watched().mutex);
    watched().folder.clear();
}

QStringList FileWatch::opened() const
{
    const std::scoped_lock lock(watched().mutex);
    QStringList names;
    for (const std::string& name : watched().opened)
        names << QString::fromStdString(name);
    return names;
}

QStringList FileWatch::touched() const
{
    QStringList names = opened();
    const std::scoped_lock lock(watched().mutex);
    for (const std::string& name : watched().names)
        names << QString::fromStdString(name);
    return names;
}

} // namespace clip::test
