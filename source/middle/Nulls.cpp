#include "middle/Nulls.h"

#include "middle/Report.h"

#include <algorithm>
#include <format>
#include <map>
#include <optional>

namespace tempra
{

namespace
{

/// The ways from a place to the optionals in it that have a value.
using Ways = std::vector<std::vector<Step>>;

/// The same steps, whatever is known about the types on the way.
bool isSame(const Place& first, const Place& second)
{
    return first.global == second.global && first.variable == second.variable &&
        std::ranges::equal(first.steps, second.steps, [](const Step& left, const Step& right)
            { return left.kind == right.kind && left.index == right.index && left.variant == right.variant; });
}

/// What is known at one point of the code.
struct Known
{
    std::vector<Place> present; ///< Optionals that have a value.
    /// Variables that tell whether an optional has a value, or with `false`, whether it has none.
    std::map<uint32_t, std::pair<Place, bool>> answers;
    /// For pointers to what a short function will use: what is known about it when it is lent.
    std::map<uint32_t, Ways> lent;
    /// The same for the structs with those pointers, for each of their fields.
    std::map<uint32_t, std::vector<Ways>> captured;

    bool has(const Place& place) const
    {
        return std::ranges::any_of(present, [&](const Place& each) { return isSame(each, place); });
    }
};

class NullCheck
{
public:
    NullCheck(const Graph& graph, const Builder::Graphs& graphs) : graph(graph), graphs(graphs) {}

    /// With what is known about the variables from outside, if this is a short function.
    void run(const std::vector<Ways>& fields)
    {
        if (!hasSteps())
        {
            return;
        }
        std::vector<Place> first;
        for (size_t i = 0; i < fields.size(); ++i)
        {
            for (const std::vector<Step>& way : fields[i])
            {
                const Type* const type = graph.captures->structure->fields[i].type;
                Place& place = first.emplace_back(Place{graph.parameters[0], nullptr,
                    {{StepKind::Follow, 0, 0, graph.captures}, {StepKind::Field, static_cast<uint32_t>(i), 0, type}}});
                if (!graph.ownsCaptures)
                {
                    place.steps.push_back({StepKind::Follow, 0, 0, type->element});
                }
                std::ranges::copy(way, std::back_inserter(place.steps));
            }
        }
        // It may run more than once, so only what still holds in its end holds when it begins.
        for (size_t before = first.size() + 1; before != first.size();)
        {
            before = first.size();
            flow(first);
            for (size_t i = 0; i < graph.blocks.size(); ++i)
            {
                if (starts[i] && graph.blocks[i].exit.kind == ExitKind::Return)
                {
                    Known known = *starts[i];
                    for (const Action& action : graph.blocks[i].actions)
                    {
                        apply(known, action);
                    }
                    std::erase_if(first, [&](const Place& place) { return !known.has(place); });
                }
            }
        }
        isReporting = true;
        for (size_t i = 0; i < graph.blocks.size(); ++i)
        {
            if (!starts[i])
            {
                continue; // It is never reached.
            }
            Known known = *starts[i];
            for (const Action& action : graph.blocks[i].actions)
            {
                apply(known, action);
            }
            use(known, graph.blocks[i].exit.operand, graph.blocks[i].exit.range);
        }
    }

private:
    const Graph& graph;
    const Builder::Graphs& graphs;
    std::vector<std::optional<Known>> starts;
    bool isReporting = false;

    void flow(const std::vector<Place>& first)
    {
        starts.assign(graph.blocks.size(), std::nullopt);
        starts[0].emplace().present = first;
        std::vector<uint32_t> open{0};
        while (!open.empty())
        {
            const uint32_t block = open.back();
            open.pop_back();
            Known known = *starts[block];
            for (const Action& action : graph.blocks[block].actions)
            {
                apply(known, action);
            }
            const Exit& exit = graph.blocks[block].exit;
            for (size_t i = 0; i < exit.targets.size(); ++i)
            {
                Known next = known;
                if (const auto answer = known.answers.find(exit.operand.place.variable); exit.kind == ExitKind::Branch &&
                    isVariable(exit.operand) && answer != known.answers.end() && answer->second.second == (i == 0))
                {
                    add(next, answer->second.first);
                }
                if (merge(exit.targets[i], std::move(next)) && !std::ranges::contains(open, exit.targets[i]))
                {
                    open.push_back(exit.targets[i]);
                }
            }
        }
    }

    static bool isVariable(const Operand& operand)
    {
        return operand.kind != Operand::Kind::Constant && operand.place.global == nullptr && operand.place.steps.empty();
    }

    /// Whether a place is in an optional.
    static bool hasStep(const Place& place) { return std::ranges::contains(place.steps, StepKind::Some, &Step::kind); }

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

    /// Most functions look into no optional, and make no short function that does.
    bool hasSteps() const
    {
        for (const GraphBlock& block : graph.blocks)
        {
            bool isFound = hasStep(block.exit.operand.place);
            for (const Action& action : block.actions)
            {
                isFound |= action.value.kind == ValueKind::Closure || hasStep(action.place) || hasStep(action.value.place) ||
                    std::ranges::any_of(action.places, hasStep);
                forOperands(action, [&](const Operand& operand) { isFound |= hasStep(operand.place); });
            }
            if (isFound)
            {
                return true;
            }
        }
        return false;
    }

    /// Without the steps to a base class, which begins where the object does.
    static Place simple(const Place& place)
    {
        Place result = place;
        std::erase_if(result.steps, [](const Step& step) { return step.kind == StepKind::Base; });
        return result;
    }

    const Type* rootType(const Place& place) const
    {
        return place.global != nullptr ? place.global->type : graph.variables[place.variable].type;
    }

    /// Whether a place has the other one in it, or is the same.
    bool canContain(const Place& outer, const Place& inner) const
    {
        if (outer.global != inner.global || outer.variable != inner.variable)
        {
            return false;
        }
        const Type* type = rootType(inner);
        for (size_t i = 0; i < outer.steps.size(); ++i)
        {
            if (i == inner.steps.size())
            {
                return false;
            }
            const Step& left = outer.steps[i];
            const Step& right = inner.steps[i];
            if (left.kind != right.kind)
            {
                const auto isItem = [](const Step& step) { return step.kind == StepKind::Element || step.kind == StepKind::Index; };
                if (!isItem(left) || !isItem(right))
                {
                    return false;
                }
            }
            else if (left.index != right.index)
            {
                if (left.kind == StepKind::Element || left.kind == StepKind::Data)
                {
                    return false;
                }
                if (left.kind == StepKind::Field)
                {
                    // Writing to one field of a union changes the others.
                    const List<Field>& fields = type->structure->fields;
                    return fields[left.index].isShared && fields[right.index].isShared;
                }
            }
            type = right.type;
        }
        return true;
    }

    static void add(Known& known, const Place& place)
    {
        if (!known.has(place))
        {
            known.present.push_back(place);
        }
    }

    /// A place may have another value from here on.
    void forget(Known& known, const Place& where) const
    {
        if (where.variable == None && where.global == nullptr)
        {
            return;
        }
        const Place place = simple(where);
        const auto isGone = [&](const Place& each)
        {
            const bool isIndex = place.steps.empty() &&
                std::ranges::any_of(
                    each.steps, [&](const Step& step) { return step.kind == StepKind::Index && step.index == place.variable; });
            return isIndex || canContain(place, each);
        };
        std::erase_if(known.present, isGone);
        std::erase_if(known.answers,
            [&](const auto& answer) { return (place.steps.empty() && answer.first == place.variable) || isGone(answer.second.first); });
    }

    /// Reports it if a place is in an optional that may be null.
    void use(const Known& known, const Place& where, SourceRange range) const
    {
        if (!isReporting || where.global != nullptr || !hasStep(where))
        {
            return;
        }
        const Place place = simple(where);
        const Type* type = rootType(place);
        Place before{place.variable, nullptr, {}};
        bool isUnchecked = false;
        for (const Step& step : place.steps)
        {
            // Behind a raw pointer, the program itself takes care of everything.
            isUnchecked |= step.kind == StepKind::Follow && (type->isNullable() ? type->element : type)->isRaw();
            if (step.kind == StepKind::Some && !isUnchecked && !known.has(before))
            {
                const std::string name = quotedName(graph, before);
                report(graph, range, std::format("{} may be null here, because it can change after it was compared with null", name),
                    "compare it again right before this, or take the value out first with '\?\?'")
                    .explain("optional");
                return;
            }
            before.steps.push_back(step);
            type = step.type;
        }
    }

    void use(const Known& known, const Operand& operand, SourceRange range) const
    {
        if (operand.kind != Operand::Kind::Constant)
        {
            use(known, operand.place, range);
        }
    }

    /// Whether the result of a step is an optional that has a value.
    static bool isPresent(const Known& known, const Value& value)
    {
        if (!value.type->is(TypeKind::Optional))
        {
            return false;
        }
        if (value.kind == ValueKind::Convert && value.conversion == Conversion::Wrap)
        {
            return true;
        }
        if (value.kind == ValueKind::Reborrow)
        {
            return known.has(simple(value.place));
        }
        if (value.kind != ValueKind::Use && value.kind != ValueKind::Convert)
        {
            return false;
        }
        const Operand& from = value.operands[0];
        if (from.kind == Operand::Kind::Constant)
        {
            return from.constant != nullptr && from.constant->kind == ExprKind::Convert && from.constant->conversion == Conversion::Wrap;
        }
        return from.type->is(TypeKind::Optional) && known.has(simple(from.place));
    }

    /// What a bool says about an optional, if anything.
    static std::optional<std::pair<Place, bool>> answerOf(const Known& known, const Value& value)
    {
        if (value.kind == ValueKind::IsPresent)
        {
            return std::pair(simple(value.place), true);
        }
        const bool isNot = value.kind == ValueKind::Unary && value.unary == UnaryOperator::Not;
        if ((isNot || value.kind == ValueKind::Use) && isVariable(value.operands[0]))
        {
            if (const auto found = known.answers.find(value.operands[0].place.variable); found != known.answers.end())
            {
                return std::pair(found->second.first, found->second.second != isNot);
            }
        }
        return std::nullopt;
    }

    /// What is known about the optionals in a place.
    static Ways waysFrom(const Known& known, const Place& where)
    {
        const Place place = simple(where);
        Ways result;
        for (const Place& each : known.present)
        {
            const auto count = static_cast<std::ptrdiff_t>(place.steps.size());
            if (each.steps.size() >= place.steps.size() &&
                isSame({each.variable, each.global, {each.steps.begin(), each.steps.begin() + count}}, place))
            {
                result.emplace_back(each.steps.begin() + count, each.steps.end());
            }
        }
        return result;
    }

    /// A short function knows what is known where it is made. As long as it is there, nobody else
    /// can change the variables that it uses.
    void noteCaptures(Known& known, const Action& action) const
    {
        const Value& value = action.value;
        if (value.kind == ValueKind::AddressOf && action.place.steps.empty())
        {
            known.lent[action.place.variable] = waysFrom(known, value.place);
        }
        else if (value.kind == ValueKind::Struct && action.place.steps.empty())
        {
            std::vector<Ways>& fields = known.captured[action.place.variable];
            fields.clear();
            for (const Operand& operand : value.operands)
            {
                const auto pointer = isVariable(operand) ? known.lent.find(operand.place.variable) : known.lent.end();
                fields.push_back(pointer != known.lent.end()      ? pointer->second
                        : operand.kind != Operand::Kind::Constant ? waysFrom(known, operand.place)
                                                                  : Ways());
            }
        }
        else if (value.kind == ValueKind::Closure && isReporting)
        {
            const uint32_t variables = value.operands.empty() ? value.place.variable : value.operands[0].place.variable;
            const auto fields = known.captured.find(variables);
            if (const auto inner = graphs.find(value.function); inner != graphs.end() && fields != known.captured.end())
            {
                NullCheck(*inner->second, graphs).run(fields->second);
            }
        }
    }

    void apply(Known& known, const Action& action) const
    {
        forOperands(action, [&](const Operand& operand) { use(known, operand, action.range); });
        const Value& value = action.value;
        switch (action.kind)
        {
        case ActionKind::Assign:
        {
            if (value.place.variable != None)
            {
                use(known, value.place, action.range);
            }
            noteCaptures(known, action);
            const bool isThere = isPresent(known, value);
            const std::optional<std::pair<Place, bool>> answer = answerOf(known, value);
            if (value.isMutable && (value.kind == ValueKind::AddressOf || value.kind == ValueKind::Reborrow))
            {
                // While somebody can change it through that pointer, nobody else looks at it. So
                // it is enough to forget it here.
                Place lent = value.place;
                if (value.kind == ValueKind::Reborrow)
                {
                    const Type* type = value.type->isNullable() ? value.type->element : value.type;
                    if (value.type->isNullable())
                    {
                        lent.steps.push_back({StepKind::Some, 0, 0, type});
                    }
                    lent.steps.push_back({StepKind::Follow, 0, 0, type->element});
                }
                forget(known, lent);
            }
            moved(known, action);
            use(known, action.place, action.range);
            forget(known, action.place);
            if (isThere && action.place.global == nullptr)
            {
                add(known, simple(action.place));
            }
            if (answer && action.place.global == nullptr && action.place.steps.empty())
            {
                known.answers[action.place.variable] = *answer;
            }
            break;
        }
        case ActionKind::Call:
            moved(known, action);
            if (action.place.variable != None)
            {
                use(known, action.place, action.range);
            }
            forget(known, action.place);
            break;
        case ActionKind::Assembly:
            for (const Place& place : action.places)
            {
                use(known, place, action.range);
                forget(known, place);
            }
            break;
        case ActionKind::Begin:
        case ActionKind::End:
        case ActionKind::Drop:
        case ActionKind::Forget:
        case ActionKind::Initialize:
        case ActionKind::ReleaseMemory: forget(known, action.place); break;
        default: break;
        }
    }

    void moved(Known& known, const Action& action) const
    {
        forOperands(action,
            [&](const Operand& operand)
            {
                if (operand.kind == Operand::Kind::Move)
                {
                    forget(known, operand.place);
                }
            });
    }

    /// Keeps only what holds on every way to a block. Returns whether that changed something.
    bool merge(uint32_t block, Known known)
    {
        std::optional<Known>& start = starts[block];
        if (!start)
        {
            start = std::move(known);
            return true;
        }
        start->lent.clear(); // They are used up before a block ends.
        start->captured.clear();
        const size_t before = start->present.size() + start->answers.size();
        std::erase_if(start->present, [&](const Place& place) { return !known.has(place); });
        std::erase_if(start->answers,
            [&](const auto& answer)
            {
                const auto found = known.answers.find(answer.first);
                return found == known.answers.end() || !isSame(found->second.first, answer.second.first) ||
                    found->second.second != answer.second.second;
            });
        return start->present.size() + start->answers.size() != before;
    }
};

} // namespace

void checkNulls(const Builder::Graphs& graphs)
{
    for (const auto& [function, graph] : graphs)
    {
        // Those that use variables from outside are looked at where they are made.
        if (graph != nullptr && graph->captures == nullptr)
        {
            NullCheck(*graph, graphs).run({});
        }
    }
}

} // namespace tempra
