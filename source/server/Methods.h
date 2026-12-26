#pragma once

#include "semantic/Index.h"

#include <string>
#include <vector>

namespace tempra
{

// Methods that a type gets from what it is built on, as they are written in it.

/// Writes types and signatures for a file, which may know a module by another name or not at all.
class SignatureWriter
{
public:
    explicit SignatureWriter(const Module& target) : target(target) {}

    /// The type, with the names of modules that the file needs in front.
    std::string typeOf(const Type* type);
    /// Everything from the result up to the body. `names` can replace the names of the parameters.
    std::string signatureOf(const Function& function, const std::vector<std::string>& names = {});

    /// What the file has to import before it can use what was written.
    const std::vector<std::string>& imports() const { return missing; }

private:
    const Module& target;
    std::vector<std::string> missing;

    std::string nameOf(const TypeInfo& info, std::string_view name);
    std::string prefixFor(const Module* module);
};

/// In the order in which their types declare them.
void sortAsWritten(std::vector<const Function*>& methods);

/// The methods of the base classes that a class can still override. Those that it has to come first.
std::vector<const Function*> overridableMethods(const StructInfo& info);

/// `public ` for example, or nothing.
std::string accessBefore(Access access);

/// The type that is declared at a node. Of a generic one, this is what stands for all of its kind.
const TypeInfo* findType(const Program& program, const Module& module, const Node* declaration);

/// The innermost type around a place in a file, or null.
const Node* typeAround(const SyntaxTree& tree, uint32_t offset);

} // namespace tempra
