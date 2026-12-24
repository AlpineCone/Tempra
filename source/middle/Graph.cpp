#include "middle/Graph.h"

#include <llvm/ADT/StringExtras.h>

#include <format>
#include <iterator>

namespace tempra
{

const Type* typeOf(const Graph& graph, const Place& place)
{
    if (!place.steps.empty())
    {
        return place.steps.back().type;
    }
    return place.global != nullptr ? place.global->type : graph.variables[place.variable].type;
}

namespace
{

/// Writes a graph as text.
class Dump
{
public:
    explicit Dump(const Graph& graph) : graph(graph) {}

    std::string text;

    void whole()
    {
        print("{}(", graph.name);
        for (const uint32_t parameter : graph.parameters)
        {
            print("{}{}", parameter == graph.parameters.front() ? "" : ", ", declaration(parameter));
        }
        print(") {}\n", toString(graph.variables[0].type));
        for (uint32_t i = 1; i < graph.variables.size(); ++i)
        {
            if (!graph.variables[i].isParameter)
            {
                print("    {}\n", declaration(i));
            }
        }
        for (size_t i = 0; i < graph.blocks.size(); ++i)
        {
            print("  {}:\n", i);
            for (const Action& action : graph.blocks[i].actions)
            {
                print("    {}\n", toText(action));
            }
            print("    {}\n", toText(graph.blocks[i].exit));
        }
    }

private:
    const Graph& graph;

    template <typename... Parts>
    void print(std::format_string<Parts...> format, Parts&&... parts)
    {
        std::format_to(std::back_inserter(text), format, std::forward<Parts>(parts)...);
    }

    std::string nameOf(uint32_t variable) const
    {
        return variable == 0 ? "result" : std::format("{}#{}", graph.variables[variable].name, variable);
    }

    std::string declaration(uint32_t variable) const
    {
        return std::format("{} {}", toString(graph.variables[variable].type), nameOf(variable));
    }

    std::string toText(const Place& place) const
    {
        if (place.global == nullptr && place.variable == None)
        {
            return "nothing";
        }
        std::string result = place.global != nullptr ? std::string(place.global->name) : nameOf(place.variable);
        const Type* before = place.global != nullptr ? place.global->type : graph.variables[place.variable].type;
        for (const Step& step : place.steps)
        {
            switch (step.kind)
            {
            case StepKind::Follow: result = std::format("(*{})", result); break;
            case StepKind::Field: result += std::format(".{}", before->structure->fields[step.index].name); break;
            case StepKind::Element: result += std::format("[{}]", step.index); break;
            case StepKind::Index: result += std::format("[{}]", nameOf(step.index)); break;
            case StepKind::Data: result += std::format(".{}({})", before->enumeration->variants[step.variant].name, step.index); break;
            case StepKind::Some: result += "?"; break;
            case StepKind::Success: result += "!"; break;
            case StepKind::Failure: result += ".error"; break;
            case StepKind::Base: result += std::format(".as {}", toString(step.type)); break;
            }
            before = step.type;
        }
        return result;
    }

    std::string toText(const Operand& operand) const
    {
        if (operand.kind != Operand::Kind::Constant)
        {
            return (operand.kind == Operand::Kind::Move ? "move " : "") + toText(operand.place);
        }
        const Expr* constant = operand.constant;
        if (constant == nullptr)
        {
            return "zero";
        }
        switch (constant->kind)
        {
        case ExprKind::Integer: return llvm::toString(*constant->integer, 10);
        case ExprKind::Float: return std::format("{}", constant->real->convertToDouble());
        case ExprKind::Null: return "null";
        case ExprKind::String: return std::format("\"{}\"", constant->text);
        case ExprKind::Function: return std::string(constant->function->name);
        default: return "constant";
        }
    }

    std::string toText(const std::vector<Operand>& operands) const
    {
        std::string result;
        for (const Operand& operand : operands)
        {
            result += (result.empty() ? "" : ", ") + toText(operand);
        }
        return result;
    }

    std::string toText(const Value& value) const
    {
        const std::string operands = toText(value.operands);
        const auto about = [&](std::string_view name) { return std::format("{}({})", name, toText(value.place)); };
        const auto with = [&](std::string_view name) { return std::format("{}({})", name, operands); };
        switch (value.kind)
        {
        case ValueKind::Use: return operands;
        case ValueKind::AddressOf: return std::format("&{}{}", value.isMutable ? "var " : "", toText(value.place));
        case ValueKind::Reborrow: return about(value.isMutable ? "lend var" : "lend");
        case ValueKind::Unary: return std::format("{}{}", spelling(value.unary), operands);
        case ValueKind::Binary:
            return std::format("{} {} {}", toText(value.operands[0]), spelling(value.binary), toText(value.operands[1]));
        case ValueKind::Convert: return std::format("convert({}) to {}", operands, toString(value.type));
        case ValueKind::Fail: return with("error");
        case ValueKind::Struct: return with(toString(value.type));
        case ValueKind::Array: return std::format("[{}]", operands);
        case ValueKind::Fill: return std::format("[{}; {}]", operands, value.type->length);
        case ValueKind::Variant: return with(value.type->enumeration->variants[value.index].name);
        case ValueKind::Closure: return value.operands.empty() ? about("closure") : with("closure");
        case ValueKind::Slice: return with("slice");
        case ValueKind::Length: return about("length");
        case ValueKind::Data: return about("data");
        case ValueKind::Tag: return about("tag");
        case ValueKind::IsPresent: return about("isPresent");
        case ValueKind::IsFailure: return about("isFailure");
        case ValueKind::Offset: return with("offset");
        case ValueKind::MakeSlice: return with("makeSlice");
        case ValueKind::SameElements: return with("sameElements");
        case ValueKind::Allocate: return std::format("allocate({}) for {}", operands, toString(value.type));
        case ValueKind::VolatileRead: return with("volatileRead");
        case ValueKind::Uninitialized: return "uninitialized";
        }
        return "";
    }

    static std::string_view nameOf(GlueKind kind) { return kind == GlueKind::Drop ? "drop" : kind == GlueKind::Equal ? "equal" : "hash"; }

    std::string toText(const Call& call) const
    {
        const std::string arguments = toText(call.arguments);
        switch (call.kind)
        {
        case CallKind::Direct: return std::format("{}({})", call.function->name, arguments);
        case CallKind::Pointer: return std::format("({})({})", toText(call.callee), arguments);
        case CallKind::Interface: return std::format("interface {}({})", call.function->name, arguments);
        case CallKind::Virtual: return std::format("virtual {}({})", call.function->name, arguments);
        case CallKind::Glue: return std::format("{} {}({})", nameOf(call.glue), toString(call.type), arguments);
        }
        return "";
    }

    std::string toText(const Action& action) const
    {
        const std::string place = toText(action.place);
        switch (action.kind)
        {
        case ActionKind::Assign: return std::format("{} = {}", place, toText(action.value));
        case ActionKind::Call: return std::format("{} = {}", place, toText(action.call[0]));
        case ActionKind::Begin: return "begin " + place;
        case ActionKind::End: return "end " + place;
        case ActionKind::Drop: return std::format("drop {}{}", place, action.isCertain ? "" : " if it is there");
        case ActionKind::Forget: return "forget " + place;
        case ActionKind::Initialize: return "initialize " + place;
        case ActionKind::Require: return "require " + place;
        case ActionKind::Disarm: return "disarm " + place;
        case ActionKind::SetClass: return "setClass " + place;
        case ActionKind::VolatileWrite: return std::format("volatileWrite({})", toText(action.operands));
        case ActionKind::Assembly: return std::format("asm({})", toText(action.operands));
        case ActionKind::ReleaseMemory: return "release " + place;
        }
        return "";
    }

    std::string toText(const Exit& exit) const
    {
        std::string targets;
        for (size_t i = 0; i < exit.targets.size(); ++i)
        {
            const std::string number = i < exit.numbers.size() ? llvm::toString(exit.numbers[i], 10) + ": " : "";
            targets += std::format("{}{}{}", i == 0 ? "" : ", ", number, exit.targets[i]);
        }
        switch (exit.kind)
        {
        case ExitKind::Goto: return "goto " + targets;
        case ExitKind::Branch: return std::format("if {} goto {}", toText(exit.operand), targets);
        case ExitKind::Switch: return std::format("switch {} goto {}", toText(exit.operand), targets);
        case ExitKind::Return: return "return";
        case ExitKind::Unreachable: return "unreachable";
        case ExitKind::Panic: return std::format("panic({})", toText(exit.operand));
        }
        return "";
    }
};

} // namespace

std::string dump(const Graph& graph)
{
    Dump dump(graph);
    dump.whole();
    return std::move(dump.text);
}

} // namespace tempra
