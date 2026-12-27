#pragma once

#include "driver/Project.h"

#include <filesystem>
#include <string>

namespace tempra
{

/// The list `packages` in a `project.tempra`. Changes leave everything else in the file as
/// it is, with its comments. They fail if a function makes the list, because only its author
/// knows where a change belongs then.
class PackageList
{
public:
    explicit PackageList(const std::filesystem::path& folder);

    bool add(const ProjectPackage& package);
    bool remove(const std::string& name);
    /// Changes one field of a package, such as `hash`.
    bool set(const std::string& name, const std::string& field, const std::string& value);
    /// Takes away one field of a package, if it is there.
    bool clear(const std::string& name, const std::string& field);

    /// Writes the file. Prints what is wrong if that fails.
    bool save() const;

    /// A package as it stands in the list.
    static std::string textOf(const ProjectPackage& package);

private:
    std::filesystem::path path;
    std::string text;
    bool isInStyle = false; ///< Whether the file was formatted, so that it stays so.

    void replace(size_t begin, size_t end, const std::string& better);
};

} // namespace tempra
