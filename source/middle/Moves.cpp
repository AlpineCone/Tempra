#include "middle/Moves.h"

#include "middle/Report.h"
#include "middle/Writer.h"
#include "semantic/Layout.h"

#include <llvm/ADT/BitVector.h>

#include <algorithm>
#include <deque>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <set>

namespace tempra
{

namespace
{

/// A variable or a part of it that can be there or not on its own.
struct Part
{
    Place place;
    const Type* type = nullptr;
    uint32_t parent = None;
    std::map<std::tuple<StepKind, uint32_t, uint32_t>, uint32_t> children{};
    uint32_t end = 0; ///< The parts of this one have the numbers from its own to here.
    /// Not a value, but whether the destructor of the parent will run.
    bool isDestructor = false;
    /// Exists as soon as all of its parts do. For `this` of a constructor.
    bool isSum = false;
};

/// What is known about all parts at one point.
struct Known
{
    llvm::BitVector maybeThere;
    llvm::BitVector maybeGone;

    bool merge(const Known& other)
    {
        const auto before = std::pair(maybeThere.count(), maybeGone.count());
        maybeThere |= other.maybeThere;
        maybeGone |= other.maybeGone;
        return before != std::pair(maybeThere.count(), maybeGone.count());
    }
};

class MoveCheck : Writer
{
public:
    MoveCheck(Program& program, Properties& properties, Graph& checked) : Writer(program, properties) { graph = &checked; }

    void run()
    {
        isReachable = reachable(*graph);
        for (size_t i = 0; i < graph->blocks.size(); ++i)
        {
            if (!isReachable[i])
            {
                graph->blocks[i] = {};
            }
        }
        collect();
        number();
        flow();
        writeDrops();
    }

private:
    std::vector<bool> isReachable;
    std::vector<Part> parts; ///< Every part comes before the ones inside it.
    std::map<uint32_t, uint32_t> roots; ///< The parts that are whole variables.
    std::vector<Known> starts;
    bool isReporting = false;
    std::vector<uint32_t> flags; ///< Variables that tell whether a part is there. One for each part that needs it.

    // ---- which parts there are

    bool isTracked(const Variable& variable)
    {
        return variable.isLate || variable.isPlaceOfCaller || (!properties.isCopyable(variable.type) && !Properties::isLent(variable.type));
    }

    static bool isWhole(StepKind kind) { return kind == StepKind::Some || kind == StepKind::Success || kind == StepKind::Failure; }

    struct Found
    {
        uint32_t part = None;
        size_t steps = 0; ///< How many steps of the place it covers.
        bool isExact = false; ///< Whether the place is this part, and not something in it.
    };

    /// The smallest known part that a place is in.
    Found find(const Place& place) const
    {
        Found result;
        const auto root = roots.find(place.variable);
        if (place.global != nullptr || root == roots.end())
        {
            return result;
        }
        result = {root->second, 0, true};
        const Type* type = graph->variables[place.variable].type;
        for (const Step& step : place.steps)
        {
            if (!isWhole(step.kind) && !descend(result.part, step, type, nullptr))
            {
                result.isExact = false;
                return result;
            }
            ++result.steps;
            type = step.type;
        }
        return result;
    }

    /// Goes to a part of a part. Returns false if it is not known on its own.
    /// With `made`, makes it known.
    bool descend(uint32_t& part, Step step, const Type* type, MoveCheck* made) const
    {
        const bool isObject = type->is(TypeKind::Struct) && (step.kind == StepKind::Field || step.kind == StepKind::Base);
        if (isObject && step.kind == StepKind::Field && type->structure->fields[step.index].isShared)
        {
            return false; // The fields of a union are one.
        }
        // What a class has from its base class is a part of its own.
        while (isObject && type->structure->base != nullptr &&
            (step.kind == StepKind::Base ? type != step.type : step.index < type->structure->inheritedFields))
        {
            type = type->structure->base->type;
            if (!child(part, {StepKind::Base, 0, 0, type}, made))
            {
                return false;
            }
        }
        return step.kind == StepKind::Base || child(part, step, made);
    }

    bool child(uint32_t& part, const Step& step, MoveCheck* made) const
    {
        if (step.kind == StepKind::Index || step.kind == StepKind::Element ||
            (step.kind == StepKind::Follow && !parts[part].type->isOwned()))
        {
            return false;
        }
        const std::tuple key(step.kind, step.index, step.variant);
        const auto found = parts[part].children.find(key);
        if (found != parts[part].children.end())
        {
            part = found->second;
            return true;
        }
        if (made == nullptr)
        {
            return false;
        }
        Part result{.place = with(parts[part].place, step), .type = step.type, .parent = part};
        const auto number = static_cast<uint32_t>(parts.size());
        made->parts.push_back(std::move(result));
        made->parts[part].children[key] = number;
        part = number;
        return true;
    }

    /// Makes a place known as a part, as far as possible.
    uint32_t track(const Place& place)
    {
        const auto root = roots.find(place.variable);
        if (place.global != nullptr || root == roots.end())
        {
            return None;
        }
        uint32_t part = root->second;
        const Type* type = graph->variables[place.variable].type;
        for (const Step& step : place.steps)
        {
            if (!isWhole(step.kind) && ((isWholePart(part, type)) || !descend(part, step, type, this)))
            {
                return None;
            }
            type = step.type;
        }
        return part;
    }

    /// Whether what is in an optional is meant, whose parts are not known on their own.
    bool isWholePart(uint32_t part, const Type* type) const { return parts[part].type != type && !parts[part].type->is(TypeKind::Enum); }

    void addDestructor(uint32_t part)
    {
        const auto number = static_cast<uint32_t>(parts.size());
        parts.push_back({.place = {}, .type = nullptr, .parent = part, .children = {}, .isDestructor = true});
        parts[part].children[{StepKind::Follow, None, None}] = number;
    }

    void collect()
    {
        for (uint32_t i = 0; i < graph->variables.size(); ++i)
        {
            if (isTracked(graph->variables[i]))
            {
                roots[i] = static_cast<uint32_t>(parts.size());
                parts.push_back({.place = variablePlace(i), .type = graph->variables[i].type});
                if (graph->variables[i].isPlaceOfCaller)
                {
                    sumOf(roots[i]);
                }
            }
        }
        for (const GraphBlock& block : graph->blocks)
        {
            for (const Action& action : block.actions)
            {
                forOperands(action, [&](const Operand& operand) { trackMove(operand); });
                if (action.kind == ActionKind::Forget || action.kind == ActionKind::Initialize)
                {
                    track(action.place);
                }
                if (action.kind == ActionKind::Disarm)
                {
                    if (const uint32_t part = track(action.place); part != None)
                    {
                        addDestructor(part);
                    }
                }
            }
            trackMove(block.exit.operand);
        }
    }

    void trackMove(const Operand& operand)
    {
        const Fixed why = operand.kind == Operand::Kind::Move ? whyFixed(operand) : Fixed::Element;
        if (why == Fixed::No || why == Fixed::Destructor)
        {
            track(operand.place);
        }
    }

    /// In a constructor, every field is there on its own.
    void sumOf(uint32_t part)
    {
        const Type* type = parts[part].type;
        if (!type->is(TypeKind::Struct) || type->structure->isUnion)
        {
            return;
        }
        parts[part].isSum = true;
        const StructInfo& info = *type->structure;
        if (info.base != nullptr)
        {
            uint32_t base = part;
            child(base, {StepKind::Base, 0, 0, info.base->type}, this);
        }
        for (size_t i = info.inheritedFields; i < info.fields.size(); ++i)
        {
            uint32_t field = part;
            child(field, {StepKind::Field, static_cast<uint32_t>(i), 0, info.fields[i].type}, this);
        }
    }

    /// Gives the parts numbers so that everything in a part follows it.
    void number()
    {
        std::vector<uint32_t> order;
        std::vector<uint32_t> newNumber(parts.size());
        const auto visit = [&](const auto& self, uint32_t part) -> void
        {
            newNumber[part] = static_cast<uint32_t>(order.size());
            order.push_back(part);
            for (const auto& [key, inside] : parts[part].children)
            {
                self(self, inside);
            }
            parts[part].end = static_cast<uint32_t>(order.size());
        };
        for (const auto& [variable, part] : roots)
        {
            visit(visit, part);
        }
        std::vector<Part> sorted;
        for (const uint32_t part : order)
        {
            Part& moved = sorted.emplace_back(std::move(parts[part]));
            moved.parent = moved.parent == None ? None : newNumber[moved.parent];
            for (auto& [key, inside] : moved.children)
            {
                inside = newNumber[inside];
            }
        }
        parts = std::move(sorted);
        for (auto& [variable, part] : roots)
        {
            part = newNumber[part];
        }
    }

    // ---- what each step does

    template <typename Body>
    static void forOperands(const Action& action, const Body& body)
    {
        std::ranges::for_each(action.value.operands, body);
        for (const Call& call : action.call)
        {
            if (call.kind == CallKind::Pointer)
            {
                body(call.callee);
            }
            std::ranges::for_each(call.arguments, body);
        }
        std::ranges::for_each(action.operands, body);
    }

    void set(Known& known, uint32_t part, bool isThere) const
    {
        for (uint32_t i = part; i < parts[part].end; ++i)
        {
            setOne(known, i, isThere);
        }
    }

    static void setOne(Known& known, uint32_t part, bool isThere)
    {
        known.maybeThere[part] = isThere;
        known.maybeGone[part] = !isThere;
    }

    bool isThere(const Known& known, uint32_t part) const { return !known.maybeGone[part]; }

    /// Whether a part and all that is in it are there. The part that is not, or none.
    uint32_t firstGone(const Known& known, uint32_t part) const
    {
        for (uint32_t i = part; i < parts[part].end; ++i)
        {
            if (known.maybeGone[i] && !parts[i].isDestructor && !parts[i].isSum)
            {
                return i;
            }
        }
        return None;
    }

    enum class Fixed : uint8_t
    {
        No,
        Lent, ///< Behind a reference that only borrows.
        Element,
        Global,
        Destructor, ///< A part of something with a destructor.
        Optional, ///< A part of what is in an optional.
    };

    /// Why a value cannot be taken out of its place.
    Fixed whyFixed(const Operand& operand) const
    {
        if (operand.isUnchecked)
        {
            return Fixed::No;
        }
        const Place& place = operand.place;
        if (place.global != nullptr)
        {
            return Fixed::Global;
        }
        if (!place.steps.empty() && (place.steps.back().kind == StepKind::Index || place.steps.back().kind == StepKind::Element))
        {
            return Fixed::Element;
        }
        const Type* type = graph->variables[place.variable].type;
        Fixed result = Fixed::No;
        for (size_t i = 0; i < place.steps.size(); ++i)
        {
            const Step& step = place.steps[i];
            if (step.kind == StepKind::Index || step.kind == StepKind::Element)
            {
                return Fixed::Element;
            }
            if (step.kind == StepKind::Follow && !type->isOwned())
            {
                return Fixed::Lent;
            }
            if (step.kind == StepKind::Follow && type->is(TypeKind::InterfacePointer))
            {
                return Fixed::Lent;
            }
            if (step.kind == StepKind::Field && type->is(TypeKind::Struct) && type->structure->destructor != nullptr)
            {
                result = Fixed::Destructor;
            }
            if (isWhole(step.kind) && i + 1 < place.steps.size())
            {
                result = Fixed::Optional;
            }
            type = step.type;
        }
        return result;
    }

    void reportFixed(const Operand& operand, Fixed why, SourceRange range) const
    {
        const Place& place = operand.place;
        const Variable* variable = place.variable != None ? &graph->variables[place.variable] : nullptr;
        const std::string name = quotedName(*graph, place);
        const std::string copy = copyOf(*graph, place, operand.type);
        const std::string copyHint = copy.empty() ? "write '&' before it for a pointer to it, or make a copy"
                                                  : std::format("write {} for a copy, or '&' before it for a pointer to it", copy);
        const char* const rule = "a value that is moved gets a new owner, and only its current owner can move it";
        switch (why)
        {
        case Fixed::No: break;
        case Fixed::Lent:
            if (isCapture(*graph, place))
            {
                report(*graph, range, std::format("{} cannot be moved here, because this short function may run again", name), copyHint)
                    .explain("moved-value");
            }
            else if (variable->isAddress && variable->isParameter && place.steps.size() == 1)
            {
                report(*graph, range, std::format("{} is borrowed from the caller and cannot be moved", name),
                    variable->local != nullptr && variable->local->isThis
                        ? "write 'own' after the parameters of the method, which then takes over its object"
                        : std::format("write 'own' before the type of the parameter to take it over{}",
                              copy.empty() ? "" : std::format(", or {} for a copy", copy)))
                    .note("{}", rule)
                    .at(variable->range,
                        variable->local != nullptr && variable->local->isThis ? "" : std::format("{} is declared here without 'own'", name))
                    .explain("moved-value");
            }
            else
            {
                const bool isOfCase = variable->local != nullptr && variable->local->isOfCase &&
                    (place.steps.size() == 1 || (place.steps.size() == 2 && place.steps[1].kind == StepKind::Some));
                report(*graph, range, std::format("{} is only borrowed here and cannot be moved", name),
                    variable->local != nullptr && variable->local->isOfGuard ? "move it after the '=>', where the case has matched"
                        : isOfCase ? "write 'switch (own ...)' or 'own ... is' to move everything out of the value"
                                   : copyHint)
                    .note("{}", rule)
                    .explain("moved-value");
            }
            break;
        case Fixed::Element:
            report(*graph, range, "an element cannot be moved out of its list, because that would leave a gap",
                copy.empty() ? "take it out with a method such as 'remove', use '&' before it for a pointer to it, or make a copy"
                             : std::format("write {} for a copy, or take it out with a method such as 'remove'", copy))
                .explain("moved-value");
            break;
        case Fixed::Global:
            report(*graph, range, std::format("{} is a global variable and cannot be moved", name), copyHint).explain("moved-value");
            break;
        case Fixed::Destructor:
            report(*graph, range, std::format("{} cannot be moved, because the destructor of its object needs it", name),
                "write 'discard this;' after it in a method that ends with 'own', which leaves out the destructor")
                .explain("destructor");
            break;
        case Fixed::Optional:
            report(*graph, range, std::format("{} cannot be moved out of a value that may be null", name),
                "move the whole value into a new variable first")
                .explain("moved-value");
            break;
        }
    }

    /// Finds out where a value went, by going back from where it is missing.
    std::optional<SourceRange> findMove(uint32_t block, size_t action, uint32_t part) const
    {
        std::vector<std::vector<uint32_t>> before(graph->blocks.size());
        for (uint32_t i = 0; i < graph->blocks.size(); ++i)
        {
            for (const uint32_t target : graph->blocks[i].exit.targets)
            {
                before[target].push_back(i);
            }
        }
        std::set<uint32_t> visited;
        std::deque<std::pair<uint32_t, size_t>> open{{block, action}};
        while (!open.empty())
        {
            const auto [at, count] = open.front();
            open.pop_front();
            bool isSet = false;
            for (size_t i = count; i-- > 0 && !isSet;)
            {
                const Action& each = graph->blocks[at].actions[i];
                std::optional<SourceRange> found;
                forOperands(each,
                    [&](const Operand& operand)
                    {
                        if (operand.kind == Operand::Kind::Move && whyFixed(operand) == Fixed::No)
                        {
                            const Found moved = find(operand.place);
                            if (moved.part != None && moved.isExact && part >= moved.part && part < parts[moved.part].end)
                            {
                                found = each.range;
                            }
                        }
                    });
                if (found)
                {
                    return found;
                }
                if (each.kind == ActionKind::Assign || each.kind == ActionKind::Call || each.kind == ActionKind::Initialize ||
                    each.kind == ActionKind::Begin)
                {
                    const Found target = find(each.place);
                    isSet = target.part != None && target.isExact && part >= target.part && part < parts[target.part].end;
                }
            }
            if (isSet)
            {
                continue;
            }
            for (const uint32_t previous : before[at])
            {
                if (isReachable[previous] && visited.insert(previous).second)
                {
                    open.emplace_back(previous, graph->blocks[previous].actions.size());
                }
            }
        }
        return std::nullopt;
    }

    uint32_t reportBlock = 0;
    size_t reportAction = 0;

    void reportGone(uint32_t part, SourceRange range) const
    {
        const Part& missing = parts[part];
        const std::string name = quotedName(*graph, missing.place);
        if (const std::optional<SourceRange> moved = findMove(reportBlock, reportAction, part))
        {
            const std::string copy = copyOf(*graph, missing.place, missing.type);
            const char* const rule = "a value has one owner. Assigning it, returning it or passing it to an 'own' parameter moves it";
            if (moved->begin == range.begin && moved->end == range.end)
            {
                report(*graph, range, std::format("{} is moved in an earlier pass of this loop", name),
                    copy.empty() ? "move it after the loop, or make a copy in every pass" : std::format("write {} to pass on a copy", copy))
                    .note("{}", rule)
                    .explain("moved-value");
                return;
            }
            const uint32_t line = lineOf(*graph, *moved);
            const bool isSame = line == lineOf(*graph, range);
            report(*graph, range, std::format("{} was moved {}", name, isSame ? "before this" : std::format("in line {}", line)),
                copy.empty() ? "make a copy there, or borrow it with '&'" : std::format("write {} there to pass on a copy", copy))
                .at(*moved, std::format("{} is moved here", name))
                .note("{}", rule)
                .explain("moved-value");
            return;
        }
        const Variable& variable = graph->variables[missing.place.variable];
        if (variable.isPlaceOfCaller)
        {
            const bool isAll = missing.place.steps.empty();
            report(*graph, range,
                std::format(
                    "{} is used before the constructor has given {} a value", isAll ? "'this'" : name, isAll ? "every field" : "it"),
                isAll ? "give every field a value first" : std::format("write '{} = ...;' before this", nameOf(*graph, missing.place)))
                .explain("constructor");
            return;
        }
        report(*graph, range, std::format("{} may have no value here", name),
            "give it a value where it is declared, or on every way that leads here")
            .at(variable.range, variable.isLate ? std::format("{} is declared here without a value", name) : "")
            .explain("uninitialized");
    }

    /// Something needs the value in a place, or only the way to it.
    void use(const Known& known, const Place& place, SourceRange range, bool isWayOnly = false) const
    {
        const Found found = find(place);
        if (found.part == None || (isWayOnly && found.isExact && place.steps.empty()))
        {
            return;
        }
        uint32_t gone = None;
        if (isWayOnly && found.isExact)
        {
            // The parts around it must be there, unless they are only the sum of it.
            for (uint32_t around = parts[found.part].parent; around != None && gone == None; around = parts[around].parent)
            {
                gone = isThere(known, around) || parts[around].isSum ? None : around;
            }
        }
        else if (found.isExact)
        {
            gone = firstGone(known, found.part);
        }
        else if (!isThere(known, found.part) || parts[found.part].isSum)
        {
            gone = parts[found.part].isSum ? firstGone(known, found.part) : found.part;
        }
        if (gone != None && isReporting)
        {
            reportGone(gone, range);
        }
    }

    void take(Known& known, const Operand& operand, SourceRange range)
    {
        if (operand.kind == Operand::Kind::Constant)
        {
            return;
        }
        use(known, operand.place, range);
        if (operand.kind == Operand::Kind::Copy)
        {
            return;
        }
        const Fixed why = whyFixed(operand);
        const Found found = find(operand.place);
        if (why != Fixed::No)
        {
            // After `discard this`, the destructor needs nothing any more.
            const bool isGood = why == Fixed::Destructor && isDisarmed(known, operand.place);
            if (isReporting && !isGood && !properties.isCopyable(operand.type) && !Properties::isLent(operand.type))
            {
                reportFixed(operand, why, range);
            }
            if (why == Fixed::Destructor && found.isExact && found.part != None)
            {
                set(known, found.part, false);
            }
            return;
        }
        if (found.isExact && found.part != None)
        {
            set(known, found.part, false);
        }
    }

    bool isDisarmed(const Known& known, const Place& place) const
    {
        for (const Part& part : parts)
        {
            if (part.isDestructor && parts[part.parent].place.variable == place.variable &&
                !known.maybeThere[static_cast<uint32_t>(&part - parts.data())])
            {
                return true;
            }
        }
        return false;
    }

    /// A place gets a value.
    void give(Known& known, const Place& place, SourceRange range)
    {
        if (place.variable == None)
        {
            return;
        }
        Found found = find(place);
        const Type* around = place.steps.size() > 1 ? place.steps[place.steps.size() - 2].type : graph->variables[place.variable].type;
        if (found.part != None && !found.isExact && found.steps + 1 == place.steps.size() && place.steps.back().kind == StepKind::Field &&
            around->structure->fields[place.steps.back().index].isShared)
        {
            found.isExact = true; // One field of a union is all of it.
        }
        else
        {
            use(known, place, range, true);
        }
        if (found.part == None || !found.isExact)
        {
            return;
        }
        const Variable& variable = graph->variables[place.variable];
        if (isReporting && place.steps.empty() && variable.isLate && !variable.isMutable && known.maybeThere[found.part])
        {
            report(*graph, range, std::format("'{}' may have a value already and is immutable", variable.name),
                std::format("declare '{}' with 'var'", variable.name))
                .at(variable.range, std::format("'{}' is declared here without 'var'", variable.name))
                .explain("immutable");
        }
        set(known, found.part, true);
    }

    void apply(Known& known, const Action& action)
    {
        forOperands(action, [&](const Operand& operand) { take(known, operand, action.range); });
        switch (action.kind)
        {
        case ActionKind::Assign:
            if (action.value.place.variable != None)
            {
                use(known, action.value.place, action.range, action.value.isForMaking);
            }
            give(known, action.place, action.range);
            break;
        case ActionKind::Call:
        case ActionKind::Initialize: give(known, action.place, action.range); break;
        case ActionKind::Assembly:
            for (const Place& place : action.places)
            {
                give(known, place, action.range);
            }
            break;
        case ActionKind::Require:
            if (const Found found = find(action.place); found.part != None && isReporting)
            {
                if (const uint32_t gone = firstGone(known, found.part); gone != None)
                {
                    report(*graph, action.range,
                        std::format("the constructor does not always give {} a value", quotedName(*graph, parts[gone].place)),
                        "set it on every way through the constructor, or give it a value where it is declared")
                        .explain("constructor");
                }
            }
            break;
        case ActionKind::Begin:
        case ActionKind::Forget:
        case ActionKind::Drop:
            if (const Found found = find(action.place); found.part != None && found.isExact)
            {
                set(known, found.part, false);
            }
            break;
        case ActionKind::Disarm:
            if (const Found found = find(action.place); found.part != None)
            {
                for (const auto& [key, inside] : parts[found.part].children)
                {
                    if (parts[inside].isDestructor)
                    {
                        setOne(known, inside, false);
                    }
                }
            }
            break;
        default: break;
        }
    }

    void flow()
    {
        const auto count = static_cast<unsigned>(parts.size());
        starts.assign(graph->blocks.size(), {llvm::BitVector(count), llvm::BitVector(count)});
        starts[0].maybeGone.set();
        for (const uint32_t parameter : graph->parameters)
        {
            const auto root = roots.find(parameter);
            if (root != roots.end() && !graph->variables[parameter].isPlaceOfCaller)
            {
                set(starts[0], root->second, true);
            }
        }
        std::vector<bool> isVisited(graph->blocks.size());
        std::vector<uint32_t> open{0};
        isVisited[0] = true;
        while (!open.empty())
        {
            const uint32_t block = open.back();
            open.pop_back();
            Known known = starts[block];
            for (const Action& action : graph->blocks[block].actions)
            {
                apply(known, action);
            }
            for (const uint32_t next : graph->blocks[block].exit.targets)
            {
                if (starts[next].merge(known) || !isVisited[next])
                {
                    isVisited[next] = true;
                    open.push_back(next);
                }
            }
        }
        isReporting = true;
        for (uint32_t i = 0; i < graph->blocks.size(); ++i)
        {
            if (!isReachable[i])
            {
                continue;
            }
            Known known = starts[i];
            const GraphBlock& block = graph->blocks[i];
            for (size_t k = 0; k < block.actions.size(); ++k)
            {
                reportBlock = i;
                reportAction = k;
                apply(known, block.actions[k]);
            }
            reportAction = block.actions.size();
            take(known, block.exit.operand, block.exit.range);
        }
        isReporting = false;
    }

    // ---- what ends

    bool isLast = false; ///< Whether the variable ends together with the value.

    void certainDrop(const Place& place)
    {
        if (properties.needsDrop(typeOf(place)))
        {
            Action& made = add(ActionKind::Drop, place);
            made.isCertain = true;
            made.isLast = isLast;
        }
    }

    /// Does something only if a part is there.
    template <typename Body>
    void ifThere(const Known& known, uint32_t part, const Body& body)
    {
        if (!known.maybeThere[part])
        {
            return;
        }
        if (!known.maybeGone[part])
        {
            body();
            return;
        }
        if (flags[part] == None)
        {
            flags[part] = declare({.type = program.types.boolean, .range = here, .isMutable = true});
        }
        const auto [there, after] = branch(variablePlace(flags[part]));
        enter(there);
        body();
        jump(after);
        enter(after);
    }

    void drop(const Known& known, uint32_t part)
    {
        const Part& whole = parts[part];
        if (!properties.needsDrop(whole.type))
        {
            return;
        }
        bool isAnyThere = false;
        bool isAnyGone = false;
        uint32_t destructor = None;
        for (uint32_t i = part; i < whole.end; ++i)
        {
            if (parts[i].isDestructor)
            {
                destructor = i;
                isAnyGone |= known.maybeGone[i];
                continue;
            }
            isAnyThere |= known.maybeThere[i] && !parts[i].isSum;
            isAnyGone |= known.maybeGone[i] && !parts[i].isSum;
        }
        if (!isAnyThere)
        {
            return;
        }
        if (!isAnyGone)
        {
            certainDrop(whole.place);
            return;
        }
        if (whole.children.empty())
        {
            ifThere(known, part, [&] { certainDrop(whole.place); });
            return;
        }
        if (whole.type->is(TypeKind::Pointer))
        {
            drop(known, whole.children.begin()->second);
            ifThere(known, part, [&] { add(ActionKind::ReleaseMemory, parts[part].place).isLast = isLast; });
            return;
        }
        if (destructor != None && destructor > part && parts[destructor].parent == part && known.maybeThere[destructor])
        {
            // As long as there is a destructor, all the rest is there as well.
            const uint32_t after = newBlock();
            ifThere(known, destructor,
                [&]
                {
                    ifThere(known, part, [&] { certainDrop(parts[part].place); });
                    jump(after);
                    enter(newBlock());
                });
            dropFields(known, part);
            jump(after);
            enter(after);
            return;
        }
        dropFields(known, part);
    }

    void dropFields(const Known& known, uint32_t part)
    {
        const Type* type = parts[part].type;
        if (type->is(TypeKind::Enum))
        {
            // A `switch` takes out all data or none, so the value is there or gone as a whole. Which
            // data there is, only its tag says.
            ifThere(known, part, [&] { certainDrop(parts[part].place); });
            return;
        }
        if (!type->is(TypeKind::Struct))
        {
            return;
        }
        const StructInfo& info = *type->structure;
        const auto partAt = [&](StepKind kind, size_t index)
        {
            const auto found = parts[part].children.find({kind, static_cast<uint32_t>(index), 0});
            return found != parts[part].children.end() ? found->second : None;
        };
        for (size_t i = info.fields.size(); i-- > info.inheritedFields;)
        {
            if (const uint32_t field = partAt(StepKind::Field, i); field != None)
            {
                drop(known, field);
            }
            else if (!info.fields[i].isShared && properties.needsDrop(info.fields[i].type))
            {
                ifThere(known, part,
                    [&] { certainDrop(with(parts[part].place, {StepKind::Field, static_cast<uint32_t>(i), 0, info.fields[i].type})); });
            }
        }
        if (info.base == nullptr)
        {
            return;
        }
        const Place base = with(parts[part].place, {StepKind::Base, 0, 0, info.base->type});
        if (const uint32_t inside = partAt(StepKind::Base, 0); inside != None)
        {
            add(ActionKind::SetClass, base);
            drop(known, inside);
            return;
        }
        ifThere(known, part,
            [&]
            {
                add(ActionKind::SetClass, base);
                certainDrop(base);
            });
    }

    void writeDrops()
    {
        flags.assign(parts.size(), None);
        const size_t count = graph->blocks.size();
        // The numbers of the first blocks stay, because others lead there.
        for (uint32_t i = 0; i < count; ++i)
        {
            if (!isReachable[i])
            {
                continue;
            }
            Known known = starts[i];
            const std::vector<Action> actions = std::move(graph->blocks[i].actions);
            Exit exit = std::move(graph->blocks[i].exit);
            graph->blocks[i] = {};
            enter(i);
            for (const Action& action : actions)
            {
                here = action.range;
                if (action.kind == ActionKind::Drop && !action.isCertain)
                {
                    const Found found = find(action.place);
                    isLast = action.isLast;
                    if (found.part != None && found.isExact)
                    {
                        drop(known, found.part);
                    }
                    else
                    {
                        certainDrop(action.place);
                    }
                }
                else
                {
                    graph->blocks[current].actions.push_back(action);
                }
                apply(known, action);
            }
            graph->blocks[current].exit = std::move(exit);
        }
        writeFlags();
    }

    /// Keeps the flags up to date.
    void writeFlags()
    {
        if (std::ranges::all_of(flags, [](uint32_t flag) { return flag == None; }))
        {
            return;
        }
        const auto update = [&](const Known& before, const Known& after)
        {
            for (uint32_t i = 0; i < parts.size(); ++i)
            {
                const bool isNew = before.maybeThere[i] != after.maybeThere[i] || before.maybeGone[i] != after.maybeGone[i];
                if (flags[i] != None && isNew)
                {
                    assign(variablePlace(flags[i]),
                        value(ValueKind::Use, program.types.boolean, {number(after.maybeThere[i], program.types.boolean)}));
                }
            }
        };
        for (uint32_t i = 0; i < graph->blocks.size(); ++i)
        {
            const std::vector<Action> actions = std::move(graph->blocks[i].actions);
            graph->blocks[i].actions.clear();
            enter(i);
            if (i == 0)
            {
                Known nothing = starts[0];
                nothing.maybeThere.reset();
                nothing.maybeGone.reset();
                update(nothing, starts[0]);
            }
            for (const Action& action : actions)
            {
                here = action.range;
                graph->blocks[i].actions.push_back(action);
                // A step makes a part certain in one way or the other, or it does
                // nothing to it. So start from "both" to see what it does.
                Known both;
                both.maybeThere.resize(static_cast<unsigned>(parts.size()), true);
                both.maybeGone.resize(static_cast<unsigned>(parts.size()), true);
                Known after = both;
                if (action.kind != ActionKind::Drop)
                {
                    apply(after, action);
                }
                update(both, after);
            }
        }
    }

    using Writer::number;
};

} // namespace

void checkMoves(Program& program, Properties& properties, Graph& graph)
{
    MoveCheck(program, properties, graph).run();
}

} // namespace tempra
