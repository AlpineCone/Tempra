#include "c/Cache.h"

#include <llvm/ADT/SmallString.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/Chrono.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/xxhash.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <set>

namespace tempra
{

namespace
{

/// How long results stay that nobody uses.
constexpr std::chrono::hours KeptFor = std::chrono::days(30);

/// What the watch has seen.
struct Seen
{
    std::mutex lock;
    std::atomic<bool> isOn = false;
    std::set<std::string> files;
};

Seen Inputs;

} // namespace

std::string compilerId()
{
    static int anchor = 0;
    llvm::sys::fs::file_status status;
    if (llvm::sys::fs::status(llvm::sys::fs::getMainExecutable("tempra", &anchor), status))
    {
        return {};
    }
    return std::to_string(status.getSize()) + " " + std::to_string(status.getLastModificationTime().time_since_epoch().count());
}

std::string findCacheFolder(const std::string& kind)
{
    llvm::SmallString<128> folder;
    if (llvm::sys::path::cache_directory(folder))
    {
        llvm::sys::path::append(folder, "tempra", kind);
        if (!llvm::sys::fs::create_directories(folder))
        {
            return std::string(folder);
        }
    }
    folder.clear();
    llvm::sys::path::system_temp_directory(false, folder);
    llvm::sys::path::append(folder, "tempra", kind);
    return llvm::sys::fs::create_directories(folder) ? std::string() : std::string(folder);
}

std::string hashOf(llvm::StringRef text)
{
    const llvm::XXH128_hash_t hash = llvm::xxh3_128bits(llvm::arrayRefFromStringRef(text));
    return llvm::utohexstr(hash.high64, true, 16) + llvm::utohexstr(hash.low64, true, 16);
}

std::string surroundings(bool isAnywhere)
{
    std::string result = compilerId() + "\n";
    // Clang and what it knows about Visual Studio read these.
    for (const char* name : {"CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH", "INCLUDE", "MACOSX_DEPLOYMENT_TARGET"})
    {
        const char* const value = std::getenv(name);
        result += std::string(value != nullptr ? value : "") + "\n";
        isAnywhere &= value == nullptr;
    }
    if (isAnywhere)
    {
        return result;
    }
    llvm::SmallString<128> current;
    llvm::sys::fs::current_path(current);
    return result + current.str().str() + "\n"; // Debug information has it.
}

InputWatch::InputWatch()
{
    Inputs.files.clear();
    Inputs.isOn = true;
}

InputWatch::~InputWatch()
{
    Inputs.isOn = false;
}

std::vector<std::string> InputWatch::files() const
{
    const std::scoped_lock guard(Inputs.lock);
    return {Inputs.files.begin(), Inputs.files.end()};
}

void noteInput(const std::string& path)
{
    if (Inputs.isOn)
    {
        const std::scoped_lock guard(Inputs.lock);
        Inputs.files.insert(path);
    }
}

void markAsUsed(const std::string& path)
{
    std::error_code failure;
    const auto now = std::filesystem::file_time_type::clock::now();
    if (const auto time = std::filesystem::last_write_time(path, failure); !failure && now - time > std::chrono::days(1))
    {
        std::filesystem::last_write_time(path, now, failure);
    }
}

void removeUnused(const std::string& folder)
{
    const auto oldest = std::filesystem::file_time_type::clock::now() - KeptFor;
    std::error_code failure;
    for (std::filesystem::directory_iterator at(folder, failure), end; !failure && at != end; at.increment(failure))
    {
        std::error_code ignored;
        if (const auto time = at->last_write_time(ignored); !ignored && time < oldest)
        {
            std::filesystem::remove_all(at->path(), ignored);
        }
    }
}

} // namespace tempra
