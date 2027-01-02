#include "driver/Packages.h"

#include "c/Cache.h"
#include "driver/PackageList.h"
#include "driver/Prebuilt.h"
#include "driver/Project.h"

#include <llvm/ADT/STLFunctionalExtras.h>
#include <llvm/ADT/ScopeExit.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/SHA256.h>
#include <llvm/Support/raw_ostream.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>

namespace tempra
{

namespace fs = std::filesystem;

namespace
{

/// Where packages come from that are only named.
constexpr const char* KnownPackages = "https://github.com/AlpineCone/TempraPackages";

/// Runs Git, which shows its own errors. With `output`, that gets what it prints.
bool runGit(const std::vector<std::string>& arguments, std::string* output = nullptr)
{
    const llvm::ErrorOr<std::string> git = llvm::sys::findProgramByName("git");
    if (!git)
    {
        return fail("the program 'git' was not found", "install Git, which gets the packages");
    }
    std::vector<llvm::StringRef> command = {"git"};
    command.insert(command.end(), arguments.begin(), arguments.end());
    if (output == nullptr)
    {
        return llvm::sys::ExecuteAndWait(*git, command) == 0;
    }
    llvm::SmallString<128> written;
    if (llvm::sys::fs::createTemporaryFile("tempra", "txt", written))
    {
        return fail("cannot create a temporary file");
    }
    const llvm::scope_exit cleanup([&] { llvm::sys::fs::remove(written); });
    const std::optional<llvm::StringRef> redirects[] = {std::nullopt, written.str(), std::nullopt};
    return llvm::sys::ExecuteAndWait(*git, command, std::nullopt, redirects) == 0 && readFile(std::string(written), *output);
}

/// Removes a folder that Git made. Git marks files as read-only, which keeps Windows from
/// deleting them.
void removeFolder(const fs::path& folder)
{
    std::error_code failure;
    for (fs::recursive_directory_iterator at(folder, failure), end; !failure && at != end; at.increment(failure))
    {
        std::error_code ignored;
        if (!at->is_symlink(ignored))
        {
            fs::permissions(at->path(), fs::perms::owner_write, fs::perm_options::add, ignored);
        }
    }
    fs::remove_all(folder, failure);
}

/// `v1.2.3` or `json-1.2`: what stands in front, and the numbers.
struct Version
{
    std::string name; ///< The whole tag.
    std::string prefix;
    std::vector<uint32_t> numbers{};
};

std::optional<Version> versionOf(const std::string& tag)
{
    Version version{.name = tag, .prefix = tag.substr(0, tag.find_last_not_of("0123456789.") + 1)};
    llvm::StringRef rest = llvm::StringRef(tag).drop_front(version.prefix.size());
    while (!rest.empty())
    {
        const auto [part, others] = rest.split('.');
        if (part.getAsInteger(10, version.numbers.emplace_back()) || (others.empty() && rest.ends_with(".")))
        {
            return std::nullopt;
        }
        rest = others;
    }
    return version.numbers.empty() ? std::nullopt : std::optional(version);
}

/// The names of the versions in a repository.
struct Versions
{
    std::string branch; ///< The usual one.
    std::vector<Version> tags;

    bool read(const std::string& address)
    {
        std::string text;
        if (!runGit({"ls-remote", "--symref", "--", address, "HEAD", "refs/tags/*"}, &text))
        {
            return fail("cannot reach '" + address + "'", "check the address and the connection to the internet");
        }
        llvm::StringRef rest = text;
        while (!rest.empty())
        {
            const auto [line, others] = rest.split('\n');
            rest = others;
            auto [first, name] = line.trim().split('\t');
            if (first.consume_front("ref: refs/heads/"))
            {
                branch = first;
            }
            else if (name.consume_front("refs/tags/") && !name.ends_with("^{}"))
            {
                if (std::optional<Version> version = versionOf(name.str()))
                {
                    tags.push_back(std::move(*version));
                }
            }
        }
        return true;
    }

    /// The highest of the versions that begin like this, up to those with another first number.
    const Version* newest(const std::string& prefix, std::optional<uint32_t> first = std::nullopt) const
    {
        const Version* found = nullptr;
        for (const Version& each : tags)
        {
            if (each.prefix == prefix && (!first || each.numbers[0] == *first) && (found == nullptr || each.numbers > found->numbers))
            {
                found = &each;
            }
        }
        return found;
    }

    /// The version for somebody who did not say which one.
    std::string usual(const std::string& name) const
    {
        for (const std::string& prefix : {name + "-", name + "-v", name + "/", name + "/v", std::string("v"), std::string()})
        {
            if (const Version* const found = newest(prefix))
            {
                return found->name;
            }
        }
        return branch.empty() ? "main" : branch;
    }
};

/// Whether this is the whole number of a commit, which always means the same files.
bool isCommit(const std::string& version)
{
    return version.size() == 40 && std::ranges::all_of(version, llvm::isHexDigit);
}

/// A version of a repository, in a folder that is gone again afterwards.
class Checkout
{
public:
    /// With `wantsPrebuilt`, packages come with libraries in place of their files in C, where somebody has made those.
    explicit Checkout(const fs::path& project, bool wantsPrebuilt = false)
        : place(project / "libraries" / ".unfinished"), wantsPrebuilt(wantsPrebuilt)
    {
    }

    ~Checkout()
    {
        removeFolder(place);
        std::error_code failure;
        fs::remove(place.parent_path(), failure); // Only if it is empty.
    }

    Checkout(const Checkout&) = delete;
    Checkout& operator=(const Checkout&) = delete;

    /// Gets one folder of a version, or everything if `folder` is empty. The version is a tag,
    /// a branch, or a whole commit.
    bool get(const std::string& address, const std::string& version, const std::string& folder)
    {
        isPart = !folder.empty();
        repository = address;
        removeFolder(place);
        std::error_code failure;
        fs::create_directories(place.parent_path(), failure);
        if (isCommit(version))
        {
            fs::create_directories(place, failure);
            const std::string at = place.string();
            const bool isThere = runGit({"-C", at, "init", "--quiet"}) && runGit({"-C", at, "remote", "add", "origin", "--", address}) &&
                (!isPart || (runGit({"-C", at, "config", "extensions.partialClone", "origin"}) && runGit({"-C", at, "sparse-checkout", "init", "--cone"}))) &&
                runGit({"-C", at, "fetch", "--quiet", "--depth", "1", isPart ? "--filter=blob:none" : "--no-tags", "origin", version}) &&
                runGit({"-C", at, "-c", "advice.detachedHead=false", "checkout", "--quiet", "FETCH_HEAD"});
            return isThere
                ? hasFolder(address, version, folder)
                : fail(std::format("cannot get the commit '{}' of '{}'", version, address), "check that the repository has this commit");
        }
        std::vector<std::string> clone = {"-c", "advice.detachedHead=false", "clone", "--quiet", "--depth", "1", "--branch", version};
        if (isPart)
        {
            // Of a repository with many packages, only some are needed.
            clone.insert(clone.end(), {"--filter=blob:none", "--sparse"});
        }
        clone.insert(clone.end(), {"--", address, place.string()});
        if (!runGit(clone))
        {
            return fail(std::format("cannot get the version '{}' of '{}'", version, address),
                "check that the repository has a tag or a branch with this name");
        }
        return hasFolder(address, version, folder);
    }

    /// The number of the commit that is here.
    std::string commit() const
    {
        std::string text;
        return runGit({"-C", place.string(), "rev-parse", "HEAD"}, &text) ? llvm::StringRef(text).trim().str() : "";
    }

    /// Gets one more folder. Returns false if there is none with this name.
    bool addFolder(const std::string& folder)
    {
        std::error_code failure;
        if (wantsPrebuilt && isPart && addPrebuilt(folder))
        {
            return true;
        }
        return (!isPart || runGit({"-C", place.string(), "sparse-checkout", "add", folder})) && fs::is_directory(place / folder, failure);
    }

    const fs::path& folder() const { return place; }

    /// The number that Git has for the content of a folder that came with libraries. Empty for all others.
    std::string prebuiltOf(const std::string& folder) const
    {
        const auto found = prebuilts.find(folder);
        return found == prebuilts.end() ? "" : found->second;
    }

    /// The folders at the top.
    std::vector<std::string> names() const
    {
        std::string text;
        std::vector<std::string> result;
        if (runGit({"-C", place.string(), "ls-tree", "-d", "--name-only", "HEAD"}, &text))
        {
            llvm::SmallVector<llvm::StringRef> lines;
            llvm::StringRef(text).split(lines, '\n', -1, false);
            for (const llvm::StringRef line : lines)
            {
                if (!line.starts_with("."))
                {
                    result.push_back(line.trim().str());
                }
            }
        }
        return result;
    }

private:
    fs::path place;
    bool wantsPrebuilt;
    bool isPart = false;
    std::string repository;
    std::map<std::string, std::string> prebuilts;

    bool addPrebuilt(const std::string& folder)
    {
        std::string text;
        if (!runGit({"-C", place.string(), "rev-parse", "--quiet", "--verify", "HEAD:" + folder}, &text))
        {
            return false;
        }
        const std::string number = llvm::StringRef(text).trim().str();
        const std::string address = prebuiltAddress(repository, fs::path(folder).filename().string(), number);
        std::error_code failure;
        fs::create_directories(place / folder, failure);
        if (address.empty() || !getPrebuilt(address, place / folder))
        {
            removeFolder(place / folder);
            return false;
        }
        prebuilts[folder] = number;
        return true;
    }

    bool hasFolder(const std::string& address, const std::string& version, const std::string& folder)
    {
        return !isPart || addFolder(folder) ||
            fail(std::format("version '{}' of '{}' has no folder '{}'{}", version, address, folder, others()));
    }

    std::string others() const
    {
        const std::vector<std::string> all = names();
        return all.empty() ? "" : ". It has " + llvm::join(all, ", ");
    }
};

/// A package in a checkout.
struct Part
{
    ProjectPackage listed; ///< As the project is going to list it.
    fs::path from;
    std::string version{}; ///< What its own project says.
    bool isProject = true; ///< Whether it has a `project.tempra`.
};

/// Finds a package in a checkout, with those that it needs from the same repository.
bool collect(Checkout& checkout, const ProjectPackage& wanted, std::vector<Part>& parts)
{
    std::vector<ProjectPackage> open = {wanted};
    for (size_t i = 0; i < open.size(); ++i)
    {
        const ProjectPackage each = open[i];
        const fs::path folder = each.folder.empty() ? checkout.folder() : checkout.folder() / each.folder;
        Part part{.listed = each, .from = folder};
        std::error_code failure;
        if (fs::is_regular_file(folder / "project.tempra", failure))
        {
            Project project;
            if (!readProject(folder, TargetOptions(), project))
            {
                return false;
            }
            part.version = project.version;
            for (const ProjectPackage& needed : project.packages)
            {
                const std::string inside = fs::path(needed.path).lexically_relative(folder).generic_string();
                if (!inside.starts_with(".."))
                {
                    continue; // It is copied with the package.
                }
                const std::string place = fs::path(needed.path).lexically_relative(checkout.folder()).generic_string();
                if (std::ranges::contains(open, needed.name, &ProjectPackage::name))
                {
                    continue;
                }
                if (place.starts_with("..") || !checkout.addFolder(place))
                {
                    return fail(std::format("the package '{}' needs '{}' from '{}', which is not in its repository", each.name, needed.name, place));
                }
                open.push_back({.name = needed.name,
                    .path = "libraries/" + needed.name,
                    .address = each.address,
                    .version = each.version,
                    .folder = place});
            }
        }
        else
        {
            part.isProject = false;
        }
        parts.push_back(std::move(part));
    }
    const std::string commit = checkout.commit();
    for (Part& part : parts)
    {
        part.listed.commit = commit;
        part.listed.prebuilt = checkout.prebuiltOf(part.listed.folder);
        if (part.listed.folder.empty())
        {
            removeFolder(checkout.folder() / ".git"); // It is not a part of the package.
        }
        part.listed.hash = contentHash(part.from);
    }
    return true;
}

/// Puts a package where the project keeps it, in place of an older one.
bool place(const Part& part, const fs::path& project)
{
    const fs::path goal = project / part.listed.path;
    std::error_code failure;
    // Moving it away first keeps the old one if something goes wrong.
    const fs::path old = goal.string() + ".old";
    const bool isThere = fs::exists(goal, failure);
    failure.clear();
    if (isThere)
    {
        removeFolder(old);
        fs::rename(goal, old, failure);
    }
    if (!failure)
    {
        fs::create_directories(goal.parent_path(), failure);
        fs::rename(part.from, goal, failure);
        if (failure && isThere)
        {
            std::error_code ignored;
            fs::rename(old, goal, ignored);
        }
    }
    if (failure)
    {
        return fail("cannot write '" + goal.generic_string() + "': " + failure.message());
    }
    if (isThere)
    {
        removeFolder(old);
    }
    return true;
}

/// The targets whose libraries a project needs: this computer, those that it lists, and maybe one more.
std::vector<std::string> targetsOf(const Project& project, const std::string& more)
{
    std::vector<std::string> names = {""};
    names.insert(names.end(), project.targets.begin(), project.targets.end());
    names.push_back(more);
    std::vector<std::string> targets;
    for (const std::string& name : names)
    {
        const std::string target = prebuiltTarget(name);
        if (!target.empty() && !std::ranges::contains(targets, target))
        {
            targets.push_back(target);
        }
    }
    return targets;
}

/// Gets the libraries of a package that lies in this folder. Packages with source files need none.
bool getLibraries(const ProjectPackage& package, const fs::path& folder, const std::vector<std::string>& targets, size_t& count)
{
    const std::string name = fs::path(package.folder).filename().string();
    return package.prebuilt.empty() ||
        tempra::getLibraries(prebuiltAddress(package.address, name, package.prebuilt), folder, targets, count);
}

/// What to say about a package with source files, for somebody who would rather have libraries.
bool couldBePrebuilt(const Part& part)
{
    return part.listed.prebuilt.empty() && part.isProject && !part.listed.folder.empty() &&
        !prebuiltAddress(part.listed.address, part.listed.name, "0").empty();
}

/// Adds packages to the project file, or shows what to add if that is not possible.
bool list(const fs::path& project, const std::vector<ProjectPackage>& packages)
{
    PackageList file(project);
    std::string left;
    for (const ProjectPackage& package : packages)
    {
        if (!file.add(package))
        {
            left += PackageList::textOf(package) + ",\n";
        }
    }
    if (!left.empty())
    {
        std::cout << "'project.tempra' does not write its packages as a plain list, so add this to 'packages' yourself:\n" << left;
        return true;
    }
    return file.save();
}

std::string nameAndVersion(const Part& part)
{
    return "'" + part.listed.name + "'" + (part.version.empty() ? "" : " " + part.version);
}

std::string joined(const std::vector<std::string>& names)
{
    return names.size() < 2 ? llvm::join(names, "")
                            : llvm::join(names.begin(), names.end() - 1, ", ") + " and " + names.back();
}

/// The project that this folder belongs to, as it stands in its file. Null after an error.
std::optional<Project> openOwn()
{
    const std::optional<fs::path> folder = findProject(".");
    if (!folder)
    {
        fail("this folder is not part of a project",
            "go to a folder with a 'project.tempra', or create a project with 'tempra new <folder>'");
        return std::nullopt;
    }
    Project project;
    return readProject(*folder, TargetOptions(), project) ? std::optional(std::move(project)) : std::nullopt;
}

const ProjectPackage* packageOf(const Project& project, const std::string& name)
{
    const auto found = std::ranges::find(project.packages, name, &ProjectPackage::name);
    return found == project.packages.end() ? nullptr : &*found;
}

/// The name for a package from this address, folder or path.
std::string importNameOf(const std::string& source)
{
    fs::path path(source);
    std::string name = (path.has_filename() ? path : path.parent_path()).filename().string();
    if (name.ends_with(".git"))
    {
        name.resize(name.size() - 4);
    }
    std::ranges::replace_if(name, [](char c) { return !llvm::isAlnum(c) && c != '_'; }, '_');
    return name;
}

/// Uses a project on this computer where it is.
int addFolder(const Project& project, const fs::path& folder, const std::string& name)
{
    std::error_code failure;
    const fs::path whole = fs::weakly_canonical(folder, failure);
    if (whole == fs::weakly_canonical(project.folder, failure))
    {
        fail("a project cannot use itself as a package", "name another folder");
        return 1;
    }
    Project used;
    if (!readProject(whole, TargetOptions(), used))
    {
        return 1;
    }
    const fs::path inside = whole.lexically_relative(fs::weakly_canonical(project.folder, failure));
    if (!list(project.folder, {{.name = name, .path = (inside.empty() ? whole : inside).generic_string()}}))
    {
        return 1;
    }
    std::cout << std::format("The project '{}' uses '{}' now.\n", project.name, name);
    return 0;
}

/// The first macro of the project that would have changed the library of one of these packages.
std::string settingAmong(const Project& project, const std::vector<Part>& parts)
{
    for (const Part& part : parts)
    {
        Prebuilt prebuilt;
        if (part.listed.prebuilt.empty() || packageOf(project, part.listed.name) != nullptr || !readPrebuilt(part.from, prebuilt))
        {
            continue;
        }
        if (const std::string setting = tempra::settingAmong(project.definitions, prebuilt); !setting.empty())
        {
            return setting;
        }
    }
    return {};
}

int addCopy(const Project& project, ProjectPackage wanted, bool wantsPrebuilt, const std::string& target)
{
    if (wanted.version.empty())
    {
        Versions versions;
        if (!versions.read(wanted.address))
        {
            return 1;
        }
        wanted.version = versions.usual(wanted.name);
    }
    std::vector<Part> parts;
    std::optional<Checkout> checkout;
    checkout.emplace(project.folder, wantsPrebuilt);
    if (!checkout->get(wanted.address, wanted.version, wanted.folder) || !collect(*checkout, wanted, parts))
    {
        return 1;
    }
    if (const std::string setting = settingAmong(project, parts); !setting.empty())
    {
        std::cout << std::format(
            "The project defines '{}', which changes the package, so this gets source files and no libraries.\n", setting);
        wantsPrebuilt = false;
        parts.clear();
        checkout.reset();
        checkout.emplace(project.folder);
        if (!checkout->get(wanted.address, wanted.version, wanted.folder) || !collect(*checkout, wanted, parts))
        {
            return 1;
        }
    }
    const std::vector<std::string> targets = targetsOf(project, target);
    std::vector<ProjectPackage> listed;
    std::vector<std::string> along;
    for (const Part& part : parts)
    {
        const bool isWanted = &part == &parts.front();
        if (!isWanted && packageOf(project, part.listed.name) != nullptr)
        {
            continue; // The project has decided about it.
        }
        const fs::path goal = project.folder / part.listed.path;
        std::error_code failure;
        size_t count = 0;
        if (fs::exists(goal, failure) && contentHash(goal) != part.listed.hash)
        {
            fail("'" + goal.generic_string() + "' already exists with other files", "move it away or delete it, and try again");
            return 1;
        }
        const bool isThere = fs::exists(goal, failure);
        if (!getLibraries(part.listed, isThere ? goal : part.from, targets, count) || (!isThere && !place(part, project.folder)))
        {
            return 1;
        }
        if (part.isProject)
        {
            listed.push_back(part.listed);
        }
        if (!isWanted)
        {
            along.push_back(nameAndVersion(part));
        }
    }
    if (!listed.empty() && !list(project.folder, listed))
    {
        return 1;
    }
    std::cout << std::format("Added {} to '{}'{}.\n", nameAndVersion(parts.front()), parts.front().listed.path,
        along.empty() ? "" : ", and what it needs: " + joined(along));
    if (wantsPrebuilt && couldBePrebuilt(parts.front()))
    {
        std::cout << "There are no libraries of this version, so its source files are compiled with the program.\n";
    }
    if (!parts.front().isProject)
    {
        std::cout << "It has no 'project.tempra', so add its C files to 'files' and its headers to 'includeFolders' yourself.\n";
    }
    return 0;
}

/// Adds what an address leads to.
int addFrom(const std::string& address, const std::string& version, const std::string& folder, bool wantsPrebuilt = true,
    const std::string& target = {})
{
    const std::string inside = folder.empty() ? "" : fs::path(folder).lexically_normal().generic_string();
    if (!folder.empty() && (!fs::path(inside).is_relative() || inside.starts_with("..") || inside == "." || inside.ends_with("/")))
    {
        fail("'" + folder + "' is not a folder in the repository",
            "write its path from the start of the repository, as in 'libraries/json'");
        return 2;
    }
    const std::string name = importNameOf(inside.empty() ? address : inside);
    if (!isImportName(name))
    {
        fail("'" + (inside.empty() ? address : inside) + "' does not end with a name that can be imported",
            "the last part must be a name such as 'json' or 'my_shapes'");
        return 2;
    }
    const std::optional<Project> project = openOwn();
    if (!project)
    {
        return 1;
    }
    if (packageOf(*project, name) != nullptr)
    {
        fail(std::format("the project already uses '{}'", name), std::format("'tempra update {}' looks for a newer version", name));
        return 1;
    }
    std::error_code failure;
    if (address.empty() || (version.empty() && inside.empty() && fs::is_regular_file(fs::path(address) / "project.tempra", failure)))
    {
        return addFolder(*project, address, name);
    }
    return addCopy(*project, {.name = name, .path = "libraries/" + name, .address = address, .version = version, .folder = inside},
        wantsPrebuilt, target);
}

/// Prints what can be added by its name alone.
int listKnown()
{
    llvm::SmallString<128> folder;
    if (llvm::sys::fs::createUniqueDirectory("tempra", folder))
    {
        fail("cannot create a temporary folder");
        return 1;
    }
    const llvm::scope_exit cleanup([&] { removeFolder(std::string(folder)); });
    Checkout checkout{std::string(folder)};
    if (!runGit({"clone", "--quiet", "--depth", "1", "--filter=blob:none", "--no-checkout", "--", KnownPackages, checkout.folder().string()}))
    {
        return 1;
    }
    for (const std::string& name : checkout.names())
    {
        std::cout << name << "\n";
    }
    return 0;
}

bool hasOptions(const std::vector<std::string>& arguments)
{
    return std::ranges::any_of(arguments, [](const std::string& text) { return text.starts_with("-"); });
}

/// The hash of files that `stamp` describes with their sizes and times. Reading everything takes a while for a large
/// package, and each build asks for this, so it is kept. `add` returns false if the result is not worth that.
std::string remembered(const std::string& stamp, fs::file_time_type newest, llvm::function_ref<bool(llvm::SHA256&)> add)
{
    const std::string kept = findCacheFolder("packages");
    const std::string record = kept.empty() ? "" : kept + "/" + hashOf(llvm::StringRef(stamp)) + ".txt";
    std::string known;
    std::getline(std::ifstream(record, std::ios::binary), known);
    if (known.size() == 64)
    {
        markAsUsed(record);
        return known;
    }
    llvm::SHA256 hash;
    const bool isGood = add(hash);
    std::string result = llvm::toHex(hash.final(), true);
    // Two changes right after each other can have the same time.
    if (isGood && !record.empty() && newest + std::chrono::seconds(3) < fs::file_time_type::clock::now())
    {
        llvm::consumeError(llvm::writeToOutput(record,
            [&](llvm::raw_ostream& stream)
            {
                stream << result << "\n";
                return llvm::Error::success();
            }));
        removeUnused(kept);
    }
    return result;
}

/// What an update found for one package.
struct Update
{
    const ProjectPackage* package = nullptr;
    std::string version;
    bool isExact = false; ///< Gets the commit that the project lists.
    bool wantsPrebuilt = false;
    std::vector<std::string> targets{}; ///< Those whose libraries have to be there.
};

/// The version that an update leads to, which is the same one for a branch. Mentions versions
/// that may need changes in the program.
bool chooseVersion(Update& update, std::map<std::string, Versions>& known)
{
    const ProjectPackage& package = *update.package;
    const std::optional<Version> now = versionOf(package.version);
    if (!update.version.empty())
    {
        return true;
    }
    update.version = package.version;
    if (update.isExact)
    {
        return true;
    }
    if (!now)
    {
        return true;
    }
    const auto [versions, isNew] = known.try_emplace(package.address);
    if (isNew && !versions->second.read(package.address))
    {
        return false;
    }
    if (!std::ranges::contains(versions->second.tags, now->name, &Version::name))
    {
        return true; // It is a branch with such a name.
    }
    update.version = versions->second.newest(now->prefix, now->numbers[0])->name;
    const Version* const highest = versions->second.newest(now->prefix);
    if (highest->numbers[0] != now->numbers[0])
    {
        std::cout << std::format(
            "There is also version {0} of '{1}', which may need changes in your code. Write 'tempra update {1} {0}' to get it.\n",
            highest->name, package.name);
    }
    return true;
}

/// Gets one package again. Returns false after an error.
bool update(const Project& project, const Update& wanted, bool isForced, std::vector<std::string>& added)
{
    const ProjectPackage& package = *wanted.package;
    const std::string shown = "'" + package.name + "'";
    std::error_code failure;
    const bool isThere = fs::exists(package.path, failure);
    if (isThere && !isForced && contentHash(package.path) != package.hash)
    {
        return fail(std::format("{} was not updated, because its files were changed here, and the changes would be lost", shown),
            std::format("save your changes elsewhere, and write 'tempra update {} --force'", package.name));
    }
    std::string before;
    if (Project old; isThere && fs::is_regular_file(fs::path(package.path) / "project.tempra", failure) && readProject(package.path, TargetOptions(), old))
    {
        before = old.version;
    }
    Checkout checkout(project.folder, wanted.wantsPrebuilt);
    std::vector<Part> parts;
    ProjectPackage goal = package;
    goal.path = fs::path(package.path).lexically_relative(project.folder).generic_string();
    goal.version = wanted.version;
    const std::string& exact = wanted.isExact && !package.commit.empty() ? package.commit : wanted.version;
    if (!checkout.get(package.address, exact, package.folder) || !collect(checkout, goal, parts))
    {
        return false;
    }
    const Part& made = parts.front();
    size_t count = 0;
    if (wanted.wantsPrebuilt && !package.prebuilt.empty() && made.listed.prebuilt.empty())
    {
        if (!isThere)
        {
            return fail(std::format("cannot get the libraries of {}", shown),
                std::format("check the connection to the internet. 'tempra update {} --sources' gets its source files", package.name));
        }
        std::cout << std::format("There is a newer '{0}', but nobody has made its libraries yet, so this one stays. 'tempra update {0} "
                                 "--sources' gets its source files.\n",
            package.name);
        return getLibraries(package, package.path, wanted.targets, count);
    }
    if (isThere && made.listed.hash == contentHash(package.path) && package.hash == made.listed.hash && wanted.version == package.version)
    {
        if (!getLibraries(package, package.path, wanted.targets, count))
        {
            return false;
        }
        std::cout << std::format("{} is up to date.\n", nameAndVersion(made));
        return true;
    }
    PackageList file(project.folder);
    if (!file.set(package.name, "version", wanted.version) || !file.set(package.name, "commit", made.listed.commit) ||
        !file.set(package.name, "hash", made.listed.hash) ||
        !(made.listed.prebuilt.empty() ? file.clear(package.name, "prebuilt") : file.set(package.name, "prebuilt", made.listed.prebuilt)))
    {
        return fail(
            std::format("{} was not updated, because the list of packages in 'project.tempra' is not written as a plain list", shown),
            "change the version in the file yourself");
    }
    if (!getLibraries(made.listed, made.from, wanted.targets, count) || !place(made, project.folder) || !file.save())
    {
        return false;
    }
    const bool isOther = !before.empty() && before != made.version;
    std::cout << (isThere ? "Updated " : "Got ") << nameAndVersion(made) << (isOther ? ", which was " + before : "") << ".\n";
    if (wanted.wantsPrebuilt && couldBePrebuilt(made))
    {
        std::cout << "There are no libraries of this version, so its source files are compiled with the program.\n";
    }
    // A newer version may need more than before.
    for (size_t i = 1; i < parts.size(); ++i)
    {
        const std::string& name = parts[i].listed.name;
        if (packageOf(project, name) != nullptr || std::ranges::contains(added, name))
        {
            continue;
        }
        const fs::path place = project.folder / parts[i].listed.path;
        if (!getLibraries(parts[i].listed, fs::exists(place, failure) ? place : parts[i].from, wanted.targets, count))
        {
            return false;
        }
        if (fs::exists(place, failure) ? contentHash(place) != parts[i].listed.hash &&
                    !fail("'" + place.generic_string() + "' already exists with other files", "move it away or delete it, and try again")
                                       : !tempra::place(parts[i], project.folder))
        {
            return false;
        }
        if (!list(project.folder, {parts[i].listed}))
        {
            return false;
        }
        added.push_back(name);
        std::cout << std::format("Added {}, which it needs now.\n", nameAndVersion(parts[i]));
    }
    return true;
}

} // namespace

bool takeOption(std::vector<std::string>& arguments, std::string_view name, std::string& value)
{
    const auto found = std::ranges::find(arguments, name);
    if (found == arguments.end())
    {
        return true;
    }
    if (found + 1 == arguments.end())
    {
        return fail(
            "the option '" + std::string(name) + "' needs a value", "write it after the option, as in '" + std::string(name) + " 1.2.0'");
    }
    value = found[1];
    arguments.erase(found, found + 2);
    return true;
}

std::string fileHash(const fs::path& path)
{
    std::error_code failure;
    if (!fs::is_regular_file(path, failure))
    {
        return {};
    }
    const fs::file_time_type time = fs::last_write_time(path, failure);
    const std::string stamp = std::format(
        "{} {} {}\n", fs::absolute(path, failure).generic_string(), fs::file_size(path, failure), time.time_since_epoch().count());
    return remembered(stamp, time,
        [&](llvm::SHA256& hash)
        {
            std::ifstream file(path, std::ios::binary);
            std::vector<char> part(size_t{1} << 20);
            while (file.read(part.data(), static_cast<std::streamsize>(part.size())) || file.gcount() != 0)
            {
                hash.update(llvm::StringRef(part.data(), static_cast<size_t>(file.gcount())));
            }
            return file.eof();
        });
}

std::string contentHash(const fs::path& folder)
{
    std::map<std::string, fs::path> files;
    std::string stamp = fs::absolute(folder).generic_string() + "\n"; ///< Is different after each usual change.
    fs::file_time_type newest = fs::file_time_type::min();
    std::error_code failure;
    const bool isPrebuilt = fs::is_regular_file(folder / "prebuilt.txt", failure);
    failure.clear();
    for (fs::recursive_directory_iterator at(folder, failure), end; !failure && at != end; at.increment(failure))
    {
        const fs::path name = at->path().filename();
        if (at.depth() == 0 && (name == "build" || (isPrebuilt && name == "prebuilt")))
        {
            at.disable_recursion_pending(); // Somebody built the package here, or got a library for one more target.
        }
        else if (at->is_regular_file(failure))
        {
            files[at->path().lexically_relative(folder).generic_string()] = at->path();
        }
    }
    for (const auto& [name, path] : files)
    {
        const fs::file_time_type time = fs::last_write_time(path, failure);
        stamp += std::format("{} {} {}\n", name, fs::file_size(path, failure), time.time_since_epoch().count());
        newest = std::max(newest, time);
    }
    return remembered(stamp, newest,
        [&](llvm::SHA256& hash)
        {
            for (const auto& [name, path] : files)
            {
                std::ifstream file(path, std::ios::binary);
                std::string text(std::istreambuf_iterator<char>(file), {});
                // Git may write other ends of lines on Windows.
                std::erase(text, '\r');
                hash.update(std::format("{} {}\n", name, text.size()));
                hash.update(text);
            }
            return !failure;
        });
}

int addPackage(const std::vector<std::string>& given)
{
    if (given == std::vector<std::string>{"--list"})
    {
        return listKnown();
    }
    std::vector<std::string> arguments = given;
    std::string version;
    std::string target;
    const bool wantsPrebuilt = std::erase(arguments, "--sources") == 0;
    if (!takeOption(arguments, "--version", version) || !takeOption(arguments, "--target", target))
    {
        return 2;
    }
    if (arguments.empty() || arguments.size() > 2 || hasOptions(arguments))
    {
        fail(arguments.empty() ? "'tempra add' needs the package to add" : "'tempra add' takes only one package",
            "write 'tempra add <name>', where 'tempra add --list' shows the names, 'tempra add <address of a Git repository> [folder in "
            "it]', "
            "or 'tempra add <folder on this computer>'. '--version <tag, branch or commit>' asks for a certain version, and '--sources' "
            "for source files in place of libraries");
        return 2;
    }
    std::error_code failure;
    const bool isName = arguments.size() == 1 && isImportName(arguments[0]) && !fs::is_directory(arguments[0], failure);
    return isName ? addFrom(KnownPackages, version, arguments[0], wantsPrebuilt, target)
                  : addFrom(arguments[0], version, arguments.size() == 2 ? arguments[1] : "", wantsPrebuilt, target);
}

int vendor(const std::vector<std::string>& arguments)
{
    if (arguments.size() < 2 || arguments.size() > 3 || hasOptions(arguments))
    {
        fail("'tempra vendor' needs an address and a version",
            "write 'tempra vendor <address of a Git repository> <tag or branch> [folder in it]'");
        return 2;
    }
    return addFrom(arguments[0], arguments[1], arguments.size() == 3 ? arguments[2] : "");
}

int updatePackages(const std::vector<std::string>& given)
{
    std::vector<std::string> arguments = given;
    const bool isForced = std::erase(arguments, "--force") != 0;
    const bool isMissing = std::erase(arguments, "--missing") != 0;
    const bool wantsSources = std::erase(arguments, "--sources") != 0;
    const bool wantsPrebuilt = std::erase(arguments, "--prebuilt") != 0;
    std::string target;
    if (!takeOption(arguments, "--target", target))
    {
        return 2;
    }
    if ((wantsSources && wantsPrebuilt) || (isMissing && (wantsSources || wantsPrebuilt)) || arguments.size() > 2 ||
        hasOptions(arguments) || (isMissing && !arguments.empty()))
    {
        fail("'tempra update' does not take these arguments",
            "write 'tempra update' for all packages, 'tempra update <name> [tag, branch or commit]' for one, or 'tempra update --missing' "
            "for those "
            "that are not in 'libraries'. '--sources' changes to source files, and '--prebuilt' to libraries");
        return 2;
    }
    const std::optional<Project> project = openOwn();
    if (!project)
    {
        return 1;
    }
    const std::vector<std::string> targets = targetsOf(*project, target);
    const auto isPrebuiltWanted = [&](const ProjectPackage& package)
    { return wantsPrebuilt || (!wantsSources && !package.prebuilt.empty()); };
    std::vector<Update> updates;
    bool isComplete = true;
    if (!arguments.empty())
    {
        const ProjectPackage* const package = packageOf(*project, arguments[0]);
        if (package == nullptr || package->address.empty())
        {
            fail(package == nullptr ? "the project does not use a package '" + arguments[0] + "'"
                                    : "'" + arguments[0] + "' has no 'address' in 'project.tempra', so its newer versions cannot be found",
                package == nullptr ? "'tempra packages' lists those that it uses"
                                   : "take it out with 'tempra remove', and add it again with 'tempra add'");
            return 1;
        }
        updates.push_back({.package = package,
            .version = arguments.size() == 2 ? arguments[1] : "",
            .wantsPrebuilt = isPrebuiltWanted(*package),
            .targets = targets});
    }
    else
    {
        for (const ProjectPackage& package : project->packages)
        {
            std::error_code failure;
            if (isMissing && fs::exists(package.path, failure))
            {
                // Only its libraries can be missing.
                size_t count = 0;
                if (!getLibraries(package, package.path, targets, count))
                {
                    return 1;
                }
                if (count != 0)
                {
                    std::cout << std::format("Got what was missing of '{}'.\n", package.name);
                    isComplete = false;
                }
            }
            else if (!package.address.empty())
            {
                updates.push_back({.package = &package,
                    .version = {},
                    .isExact = isMissing,
                    .wantsPrebuilt = isPrebuiltWanted(package),
                    .targets = targets});
            }
        }
        if (updates.empty() && isMissing)
        {
            std::cout << (isComplete ? "Nothing is missing.\n" : "");
            return 0;
        }
        if (updates.empty())
        {
            std::cout << (project->packages.empty() ? "The project uses no packages.\n"
                                                    : "No package has an 'address' in 'project.tempra'.\n");
            return 0;
        }
    }
    bool isGood = true;
    std::map<std::string, Versions> known;
    std::vector<std::string> added;
    for (Update& each : updates)
    {
        isGood &= chooseVersion(each, known) && update(*project, each, isForced, added);
    }
    return isGood ? 0 : 1;
}

int listPackages(const std::vector<std::string>& arguments)
{
    if (!arguments.empty())
    {
        fail("'tempra packages' takes no arguments");
        return 2;
    }
    ProjectGraph graph;
    const bool isGood = openProject(".", TargetOptions(), graph);
    for (const ProjectPackage& package : graph.project.packages)
    {
        // Even if something is wrong with one of them, people want to see and mend it.
        const auto used = std::ranges::find(graph.used, package.name, &UsedPackage::name);
        std::cout << std::format("{}\t{}\t{}\t{}\n", package.name, used == graph.used.end() ? "" : used->version, package.path, package.address);
    }
    for (const UsedPackage& each : graph.used)
    {
        if (each.name.contains('.'))
        {
            std::cout << std::format("{}\t{}\t{}\t\n", each.name, each.version, each.path);
        }
    }
    return isGood ? 0 : 1;
}

int removePackage(const std::vector<std::string>& arguments)
{
    if (arguments.size() != 1 || hasOptions(arguments))
    {
        fail("'tempra remove' needs the name of one package", "write 'tempra remove <name>'. 'tempra packages' lists the names");
        return 2;
    }
    const std::optional<Project> project = openOwn();
    if (!project)
    {
        return 1;
    }
    const std::string& name = arguments[0];
    const ProjectPackage* const package = packageOf(*project, name);
    if (package == nullptr)
    {
        fail("the project does not use a package '" + name + "'", "'tempra packages' lists those that it uses");
        return 1;
    }
    std::error_code failure;
    // Only what was copied goes away, and only if nobody has changed it.
    const bool isCopy = fs::path(package->path).parent_path() == project->folder / "libraries";
    const bool isGone = isCopy && !package->hash.empty() && contentHash(package->path) == package->hash;
    for (const ProjectPackage& other : project->packages)
    {
        Project user;
        if (&other == package || !fs::is_regular_file(fs::path(other.path) / "project.tempra", failure) || !readProject(other.path, TargetOptions(), user))
        {
            continue;
        }
        const ProjectPackage* const needed = packageOf(user, name);
        if (needed != nullptr && (!fs::exists(needed->path, failure) || (isGone && fs::equivalent(needed->path, package->path, failure))))
        {
            fail(std::format("'{}' cannot be removed, because '{}' needs it", name, other.name),
                std::format("remove '{}' first", other.name));
            return 1;
        }
    }
    PackageList file(project->folder);
    if (!file.remove(name))
    {
        fail("the list of packages in 'project.tempra' is not written as a plain list", "take '" + name + "' out of the file yourself");
        return 1;
    }
    if (!file.save())
    {
        return 1;
    }
    if (isGone)
    {
        removeFolder(package->path);
        fs::remove(project->folder / "libraries", failure); // Only if it is empty.
    }
    std::cout << std::format("The project '{}' does not use '{}' anymore{}.\n", project->name, name,
        isGone || !isCopy || !fs::exists(package->path, failure) ? "" : ". Its folder '" + package->path + "' is still there");
    return 0;
}

} // namespace tempra
