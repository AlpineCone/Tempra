#include "c/ObjectFiles.h"

#include "c/Cache.h"
#include "c/Compile.h"

#include <llvm/ADT/ScopeExit.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/Chrono.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Threading.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/thread.h>

#include <atomic>
#include <chrono>
#include <deque>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <optional>

namespace tempra
{

namespace
{

/// Changes whenever the files in the folder mean something else.
constexpr llvm::StringRef Format = "1";

/// Works out the hashes of files, each of them only once.
class Hashes
{
public:
    /// Gives nothing if the file cannot be read.
    std::optional<std::string> of(const std::string& path)
    {
        {
            const std::scoped_lock guard(lock);
            if (const auto found = known.find(path); found != known.end())
            {
                return found->second;
            }
        }
        std::optional<std::string> hash;
        if (const auto file = llvm::MemoryBuffer::getFile(path, false, false))
        {
            hash = hashOf((*file)->getBuffer());
        }
        const std::scoped_lock guard(lock);
        return known.emplace(path, hash).first->second;
    }

private:
    std::mutex lock;
    std::map<std::string, std::optional<std::string>> known;
};

/// Compiles one file after the other, and finds what is there already. Many
/// threads use the same one.
///
/// Each source has a file whose name is a hash of how it is compiled. It says
/// which object file was the result, which files went into it with their hashes,
/// and what the compiler had to say.
class Keeper
{
public:
    /// `isFromAnywhere` means that the sources are the same ones wherever the compiler runs.
    Keeper(std::string folder, const COptions& options, const TargetOptions& target, bool isFromAnywhere, Hashes& hashes)
        : folder(std::move(folder)), options(options), target(target), hashes(hashes)
    {
        // Files of a package are the same for every project that uses it.
        const auto isWhole = [](const std::string& path) { return llvm::sys::path::is_absolute(path); };
        common = Format.str() + "\n" +
            surroundings(
                isFromAnywhere && llvm::all_of(options.includePaths, isWhole) && (options.sysroot.empty() || isWhole(options.sysroot)));
        for (const std::string& argument : commandForC(options, target))
        {
            common += argument + "\n";
        }
        common += options.standards.c + "\n" + options.standards.cpp +
            "\n"; // Only one of them is in the command, and which one depends on the file.
    }

    /// Whether the result of an earlier time still is the right one.
    bool find(const std::string& source, bool isQuiet, std::string& object, std::string& messages)
    {
        return read(recordOf(source, isQuiet), object, messages);
    }

    bool compile(const std::string& source, bool isQuiet, std::string& object, std::string& messages)
    {
        const std::string record = recordOf(source, isQuiet);
        llvm::SmallString<128> unfinished;
        if (const std::error_code failure = llvm::sys::fs::createUniqueFile(folder + "/unfinished-%%%%%%%%", unfinished))
        {
            messages = "cannot write to '" + folder + "': " + failure.message() + "\n";
            return false;
        }
        const llvm::scope_exit cleanup([&] { llvm::sys::fs::remove(unfinished); });
        const llvm::sys::TimePoint<> start = std::chrono::system_clock::now();
        std::vector<std::string> readFiles;
        bool usesTime = false;
        if (!compileC(source, isQuiet, options, target, std::string(unfinished), messages, readFiles, usesTime))
        {
            return false;
        }
        const auto made = llvm::MemoryBuffer::getFile(unfinished, false, false);
        if (!made)
        {
            messages += "cannot read '" + std::string(unfinished) + "'\n";
            return false;
        }
        const std::string name = hashOf((*made)->getBuffer()) + ".o";
        object = folder + "/" + name;
        // The same content may be there already, and then a linker may be reading it.
        if (!llvm::sys::fs::exists(object))
        {
            if (const std::error_code failure = llvm::sys::fs::rename(unfinished, object); failure && !llvm::sys::fs::exists(object))
            {
                messages += "cannot write '" + object + "': " + failure.message() + "\n";
                return false;
            }
        }
        if (!usesTime) // Otherwise the next result is another one.
        {
            write(record, name, readFiles, start, messages);
        }
        return true;
    }

private:
    std::string folder;
    const COptions& options;
    const TargetOptions& target;
    std::string common; ///< What decides about the results of all files.
    Hashes& hashes;

    /// The file that says how the object file of this source was made.
    std::string recordOf(const std::string& source, bool isQuiet) const
    {
        const std::string warnings =
            isQuiet ? "quiet\n" : std::format("{} {}\n", static_cast<int>(options.warnings), options.warningsAreErrors);
        return folder + "/" + hashOf(common + warnings + source) + ".txt";
    }

    bool read(const std::string& record, std::string& object, std::string& messages)
    {
        const auto file = llvm::MemoryBuffer::getFile(record, false, false);
        if (!file)
        {
            return false;
        }
        auto [name, rest] = (*file)->getBuffer().split('\n');
        while (!rest.starts_with("\n"))
        {
            llvm::StringRef line;
            std::tie(line, rest) = rest.split('\n');
            const auto [hash, path] = line.split(' ');
            if (path.empty() || hashes.of(path.str()) != hash.str())
            {
                return false;
            }
            noteInput(path.str());
        }
        object = folder + "/" + name.str();
        if (!llvm::sys::fs::exists(object))
        {
            return false;
        }
        messages = rest.drop_front().str();
        markAsUsed(record);
        markAsUsed(object);
        return true;
    }

    /// Without a record, the file is compiled again the next time, so a problem here does not matter.
    void write(const std::string& record, const std::string& name, const std::vector<std::string>& readFiles, llvm::sys::TimePoint<> start,
        const std::string& messages)
    {
        std::string text = name + "\n";
        for (const std::string& path : readFiles)
        {
            if (llvm::StringRef(path).starts_with(VirtualFolder))
            {
                continue; // These belong to the compiler.
            }
            llvm::sys::fs::file_status status;
            const std::optional<std::string> hash = hashes.of(path);
            // Of a file that changed meanwhile, nobody knows which content was compiled.
            if (!hash || path.find('\n') != std::string::npos || llvm::sys::fs::status(path, status) ||
                status.getLastModificationTime() >= start)
            {
                return;
            }
            text += *hash + " " + path + "\n";
        }
        text += "\n" + messages;
        llvm::consumeError(llvm::writeToOutput(record,
            [&](llvm::raw_ostream& stream)
            {
                stream << text;
                return llvm::Error::success();
            }));
    }
};

/// Calls `work` with every number below `count`, on all processors.
void onAllProcessors(size_t count, const std::function<void(size_t)>& work)
{
    std::atomic<size_t> next = 0;
    const auto workAll = [&]
    {
        for (size_t i = next++; i < count; i = next++)
        {
            work(i);
        }
    };
    std::vector<llvm::thread> threads;
    const size_t wanted = std::min<size_t>(llvm::hardware_concurrency().compute_thread_count(), count);
    for (size_t i = 1; i < wanted; ++i)
    {
        // The default is too small for Clang on some systems.
        threads.emplace_back(std::optional<unsigned>(8u << 20), workAll);
    }
    workAll();
    for (llvm::thread& thread : threads)
    {
        thread.join();
    }
}

} // namespace

struct SourceCompiler::State
{
    std::vector<CSource> sources;
    std::set<std::string> quiet;
    std::vector<COptions> options;
    TargetOptions target;
    std::string folder;
    Hashes hashes;
    std::deque<Keeper> keepers;
    std::vector<std::string> objects;
    std::vector<std::string> said;
    std::vector<size_t> missing;

    bool isQuiet(size_t i) const { return quiet.contains(sources[i].path); }
};

SourceCompiler::SourceCompiler(
    std::vector<CSource> sources, std::set<std::string> quiet, std::vector<COptions> options, const TargetOptions& target)
    : state(std::make_unique<State>())
{
    State& all = *state;
    all.sources = std::move(sources);
    all.quiet = std::move(quiet);
    all.options = std::move(options);
    all.target = target;
    if (all.sources.empty() || (all.folder = findCacheFolder("objects")).empty())
    {
        return;
    }
    const bool isFromAnywhere = llvm::all_of(all.sources, [](const CSource& source) { return llvm::sys::path::is_absolute(source.path); });
    for (const COptions& each : all.options)
    {
        all.keepers.emplace_back(all.folder, each, all.target, isFromAnywhere, all.hashes);
    }
    all.objects.assign(all.sources.size(), "");
    all.said.resize(all.sources.size());
    std::vector<char> isThere(all.sources.size());
    onAllProcessors(all.sources.size(), [&](size_t i)
        { isThere[i] = all.keepers[all.sources[i].options].find(all.sources[i].path, all.isQuiet(i), all.objects[i], all.said[i]); });
    for (size_t i = 0; i < all.sources.size(); ++i)
    {
        if (!isThere[i])
        {
            all.missing.push_back(i);
        }
    }
}

SourceCompiler::~SourceCompiler() = default;

size_t SourceCompiler::missingCount() const
{
    return state->missing.size();
}

bool SourceCompiler::compile(Progress& progress, std::vector<std::string>& objects, std::string& messages)
{
    State& all = *state;
    if (all.sources.empty())
    {
        return true;
    }
    if (all.folder.empty())
    {
        messages = "there is no folder for object files\n";
        return false;
    }
    std::atomic<bool> isGood = true;
    onAllProcessors(all.missing.size(),
        [&](size_t index)
        {
            if (!isGood)
            {
                return;
            }
            const size_t i = all.missing[index];
            const std::string& path = all.sources[i].path;
            progress.start(path);
            if (!all.keepers[all.sources[i].options].compile(path, all.isQuiet(i), all.objects[i], all.said[i]))
            {
                all.said[i] += "tempra: '" + path + "' could not be compiled\n";
                isGood = false;
            }
        });
    for (const std::string& text : all.said)
    {
        messages += text;
    }
    objects = all.objects;
    if (!all.missing.empty())
    {
        removeUnused(all.folder); // What nobody used for a long time.
    }
    return isGood;
}

} // namespace tempra
