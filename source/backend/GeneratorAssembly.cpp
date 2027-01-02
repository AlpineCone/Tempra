#include "backend/Generator.h"

#include <llvm/IR/InlineAsm.h>

#include <format>

namespace tempra
{

using Code = llvm::Value;

/// The class of registers that "reg" stands for, or one register.
std::string Generator::constraint(const AssemblyOperand& operand) const
{
    if (operand.place != "reg")
    {
        return std::format("{{{}}}", operand.place);
    }
    const bool isReal = operand.value->type->is(TypeKind::Vector) || operand.value->type->is(TypeKind::Float);
    return !isReal ? "r" : module->getTargetTriple().isX86() ? "x" : "w";
}

namespace
{

/// The code with its operands as LLVM writes them.
std::string assemblyText(const Stmt& stmt, const std::vector<size_t>& numbers, bool isArm64)
{
    std::string text;
    for (size_t at = 0; at < stmt.code.size(); ++at)
    {
        const char letter = stmt.code[at];
        const std::optional<AssemblyReference> found = letter == '{' ? readReference(stmt.code, at) : std::nullopt;
        if (!found)
        {
            text += letter == '$' ? "$$" : std::string(1, letter);
            continue;
        }
        const Type* type = stmt.operands[found->operand].value->type;
        // ARM64 has several names for a register, one for each size.
        const bool isWhole = !isArm64 || type->is(TypeKind::Vector) || type->is(TypeKind::Pointer) || type->isNullable();
        const char natural = isWhole              ? '\0'
            : type->is(TypeKind::Float)           ? (type->bits == 16 && !type->isBrain         ? 'h'
                                                            : type->bits == 32 || type->isBrain ? 's'
                                                                                                : 'd')
            : type->bits <= 32 && type->bits != 0 ? 'w'
                                                  : '\0';
        const char modifier = found->modifier != 0 ? found->modifier : natural;
        text += modifier == '\0' ? std::format("${{{}}}", numbers[found->operand])
                                 : std::format("${{{}:{}}}", numbers[found->operand], modifier);
        at += found->length - 1;
    }
    return text;
}

} // namespace

void Generator::assembly(const Stmt& stmt, const std::vector<Operand>& operands, const std::vector<Place>& outputPlaces)
{
    const bool isX86 = module->getTargetTriple().isX86();
    // Small integers get a whole register on ARM, as C does it.
    const auto registerType = [&](const Type* type) -> llvm::Type*
    {
        const bool isSmall = !isX86 && (type->is(TypeKind::Integer) || type->is(TypeKind::Character)) && type->bits < 32;
        return isSmall ? builder.getInt32Ty() : lower(type);
    };
    const auto widened = [&](Code* value, const Type* type)
    {
        llvm::Type* wanted = registerType(type);
        return wanted == value->getType() ? value : builder.CreateIntCast(value, wanted, type->isSigned);
    };
    std::vector<std::string> outputs;
    std::vector<std::string> inputs;
    std::vector<std::string> changed;
    std::vector<llvm::Type*> results;
    std::vector<Code*> arguments;
    std::vector<Spot> spots;
    // LLVM counts the outputs first.
    std::vector<size_t> numbers(stmt.operands.size());
    size_t outputCount = 0;
    for (const AssemblyOperand& operand : stmt.operands)
    {
        outputCount += operand.kind == AsmOperand::Kind::Out || operand.kind == AsmOperand::Kind::InOut ? 1 : 0;
    }
    for (size_t i = 0; i < stmt.operands.size(); ++i)
    {
        const AssemblyOperand& operand = stmt.operands[i];
        if (operand.kind == AsmOperand::Kind::Clobber)
        {
            changed.push_back(std::format("~{{{}}}", operand.place));
            continue;
        }
        const Type* type = operand.value->type;
        if (operand.kind == AsmOperand::Kind::In)
        {
            numbers[i] = outputCount + inputs.size();
            inputs.push_back(constraint(operand));
            arguments.push_back(widened(read(operands[i]), type));
            continue;
        }
        numbers[i] = outputs.size();
        spots.push_back(spotOf(outputPlaces[i]));
        results.push_back(registerType(type));
        // The code may write an output before it has read all inputs. Who names
        // the registers knows whether that matters.
        outputs.push_back((operand.kind == AsmOperand::Kind::Out && operand.place == "reg" ? "=&" : "=") + constraint(operand));
    }
    for (size_t i = 0; i < stmt.operands.size(); ++i)
    {
        if (stmt.operands[i].kind == AsmOperand::Kind::InOut)
        {
            const Spot& spot = spots[numbers[i]];
            inputs.push_back(std::to_string(numbers[i]));
            arguments.push_back(widened(load(spot), spot.type));
        }
    }
    if (isX86)
    {
        changed.insert(changed.end(), {"~{dirflag}", "~{fpsr}", "~{flags}"});
    }
    else
    {
        changed.emplace_back("~{cc}");
    }
    std::string constraints;
    for (const auto* list : {&outputs, &inputs, &changed})
    {
        for (const std::string& each : *list)
        {
            constraints += (constraints.empty() ? "" : ",") + each;
        }
    }
    std::vector<llvm::Type*> parameters;
    for (const Code* argument : arguments)
    {
        parameters.push_back(argument->getType());
    }
    llvm::Type* result = results.empty() ? builder.getVoidTy() : results.size() == 1 ? results[0] : llvm::StructType::get(context, results);
    llvm::InlineAsm* instructions = llvm::InlineAsm::get(llvm::FunctionType::get(result, parameters, false),
        assemblyText(stmt, numbers, module->getTargetTriple().isAArch64()), constraints, true, false,
        isX86 ? llvm::InlineAsm::AD_Intel : llvm::InlineAsm::AD_ATT);
    setLocation(stmt.range);
    llvm::CallInst* call = builder.CreateCall(instructions, arguments);
    // Errors in the code come up when the object file is written.
    llvm::NamedMDNode* known = module->getOrInsertNamedMetadata(AssemblyPlaces);
    call->setMetadata("srcloc", llvm::MDNode::get(context, llvm::ConstantAsMetadata::get(builder.getInt64(known->getNumOperands() + 1))));
    const LineColumn where = file->lineColumn(stmt.range.begin);
    known->addOperand(
        llvm::MDNode::get(context, llvm::MDString::get(context, std::format("{}:{}:{}", file->path(), where.line, where.column))));
    for (size_t i = 0; i < spots.size(); ++i)
    {
        Code* made = results.size() == 1 ? call : builder.CreateExtractValue(call, static_cast<unsigned>(i));
        llvm::Type* wanted = lower(spots[i].type);
        store(made->getType() == wanted ? made : builder.CreateTrunc(made, wanted), spots[i]);
    }
}

} // namespace tempra
