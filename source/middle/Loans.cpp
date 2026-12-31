#include "middle/Loans.h"

#include "middle/Report.h"
#include "semantic/Layout.h"

#include <llvm/ADT/BitVector.h>

#include <algorithm>
#include <array>
#include <deque>
#include <format>
#include <map>
#include <optional>
#include <ranges>

namespace tempra
{

namespace
{

// A loan starts wherever an address is taken. The check follows, step by step,
// which loans each variable holds. A loan lasts as long as a variable that holds
// it is used later. During that time, its place must stay as it is.

/// Numbers of loans, sorted.
using Set = std::vector<uint32_t>;

void join(Set& target, const Set& more)
{
    if (more.empty())
    {
        return;
    }
    Set result;
    result.reserve(target.size() + more.size());
    std::ranges::set_union(target, more, std::back_inserter(result));
    target = std::move(result);
}

/// The loans of a value.
struct Held
{
    Set outer; ///< Of what the value itself points to.
    Set inner; ///< Of what those things point to, however far.

    bool operator==(const Held&) const = default;

    bool empty() const { return outer.empty() && inner.empty(); }

    void add(const Held& more)
    {
        join(outer, more.outer);
        join(inner, more.inner);
    }

    /// Both together, for what is one step further.
    Set all() const
    {
        Set result = outer;
        join(result, inner);
        return result;
    }
};

struct Loan
{
    enum class Kind : uint8_t
    {
        Place, ///< `place`
        Parameter, ///< The memory of a parameter, which the caller owns.
        Content, ///< Whatever a parameter points to.
    };
    Kind kind = Kind::Place;
    Place place;
    bool isMutable = false;
    SourceRange range;
    uint32_t parameter = None; ///< Its variable.
    bool isCapture = false; ///< For a short function that uses the place.
};

/// The loans of all variables at one point.
using Known = std::map<uint32_t, Held>;

class LoanCheck
{
public:
    LoanCheck(Properties& properties, Graph& graph, const Builder::Graphs& graphs, bool isMethodOfInterface)
        : properties(properties), graph(graph), graphs(graphs), isMethodOfInterface(isMethodOfInterface)
    {
    }

    void run()
    {
        isReachable = reachable(graph);
        collect();
        findUses();
        flow();
    }

private:
    Properties& properties;
    Graph& graph;
    const Builder::Graphs& graphs;
    const bool isMethodOfInterface;
    std::vector<bool> isReachable;
    std::vector<Loan> loans;
    std::map<const Value*, uint32_t> loanOf;
    llvm::BitVector alwaysUsed; ///< Variables that others can still look at in the end.
    std::vector<llvm::BitVector> usedAfter; ///< For each block: variables that are used behind it.
    std::vector<Known> starts;
    bool isReporting = false;
    uint32_t reportBlock = 0;
    size_t reportAction = 0;

    // ---- places

    /// Without the steps to a base class, because an object and its first part
    /// have the same fields.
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

    static const Type* reference(const Type* type) { return type->isNullable() ? type->element : type; }

    /// Whether a step leads out of the memory that belongs to the variable.
    static bool leaves(const Step& step, const Type* before)
    {
        return step.kind == StepKind::Follow && reference(before)->ownership != Ownership::Owned;
    }

    enum class Overlap : uint8_t
    {
        None,
        Behind, ///< The loan is on something that the place only points to.
        Full,
    };

    /// Whether something that happens to a place matters for a loan.
    Overlap overlap(const Place& place, const Place& lent) const
    {
        if (place.global != lent.global || place.variable != lent.variable)
        {
            return Overlap::None;
        }
        const Type* type = rootType(place);
        size_t i = 0;
        for (; i < place.steps.size() && i < lent.steps.size(); ++i)
        {
            const Step& left = place.steps[i];
            const Step& right = lent.steps[i];
            if (left.kind == right.kind)
            {
                const bool isApart = left.index != right.index;
                if (left.kind == StepKind::Element && isApart)
                {
                    return Overlap::None;
                }
                if (left.kind == StepKind::Data && left.variant == right.variant && isApart)
                {
                    return Overlap::None;
                }
                if (left.kind == StepKind::Field && isApart &&
                    !(type->structure->fields[left.index].isShared && type->structure->fields[right.index].isShared))
                {
                    return Overlap::None;
                }
            }
            type = left.type;
        }
        for (; i < lent.steps.size(); ++i)
        {
            if (leaves(lent.steps[i], type))
            {
                return Overlap::Behind;
            }
            type = lent.steps[i].type;
        }
        return Overlap::Full;
    }

    /// Whether a place is a part of the variable, and not behind some reference.
    bool isInside(const Place& place) const
    {
        const Type* type = rootType(place);
        for (const Step& step : place.steps)
        {
            if (leaves(step, type))
            {
                return false;
            }
            type = step.type;
        }
        return true;
    }

    // ---- loans

    /// A loan is only needed where the place could change while it lasts.
    bool needsLoan(const Place& place) const
    {
        if (place.global != nullptr)
        {
            return false;
        }
        const Type* type = rootType(place);
        for (const Step& step : place.steps)
        {
            const Type* followed = reference(type);
            if (step.kind == StepKind::Follow && (followed->isRaw() || (!followed->isOwned() && !followed->isMutable)))
            {
                return false;
            }
            type = step.type;
        }
        return true;
    }

    /// Whether the way to a place leads through a reference that others may have as well.
    bool isThroughShared(const Place& place) const
    {
        if (place.global != nullptr)
        {
            return false;
        }
        bool isShared = false;
        const Type* type = rootType(place);
        for (const Step& step : place.steps)
        {
            if (step.kind == StepKind::Follow && !reference(type)->isOwned())
            {
                isShared = !reference(type)->isRaw() && (isShared || !reference(type)->isMutable);
            }
            type = step.type;
        }
        return isShared;
    }

    /// The part of a place that leads to the memory where it is, without the way inside of that.
    /// Empty if it is in the variable itself.
    std::vector<Step> wayTo(const Place& place) const
    {
        size_t count = 0;
        const Type* type = rootType(place);
        for (size_t i = 0; i < place.steps.size(); ++i)
        {
            count = leaves(place.steps[i], type) ? i + 1 : count;
            type = place.steps[i].type;
        }
        return {place.steps.begin(), place.steps.begin() + static_cast<std::ptrdiff_t>(count)};
    }

    /// Whether a loan is on the same memory of a parameter as a place, so that a pointer to it
    /// must not be stored there.
    bool isInSameMemory(const Loan& loan, const Place& place) const
    {
        if (loan.kind != Loan::Kind::Place || loan.place.variable != place.variable || !graph.variables[place.variable].isParameter ||
            isCapture(graph, place))
        {
            return false;
        }
        const std::vector<Step> way = wayTo(place);
        return !way.empty() &&
            std::ranges::equal(way, wayTo(loan.place), [](const Step& left, const Step& right)
                { return left.kind == right.kind && (left.index == right.index || left.kind == StepKind::Index); });
    }

    static Place placeOfLoan(const Value& value)
    {
        Place place = simple(value.place);
        if (value.kind == ValueKind::Reborrow)
        {
            if (value.type->isNullable() || value.type->isReference())
            {
                place.steps.push_back({StepKind::Follow, 0, 0, reference(value.type)->element});
            }
        }
        return place;
    }

    void collect()
    {
        alwaysUsed.resize(static_cast<unsigned>(graph.variables.size()));
        starts.resize(graph.blocks.size());
        for (const uint32_t parameter : graph.parameters)
        {
            const Variable& variable = graph.variables[parameter];
            const auto first = static_cast<uint32_t>(loans.size());
            loans.push_back({.kind = Loan::Kind::Parameter, .place = {}, .range = variable.range, .parameter = parameter});
            loans.push_back({.kind = Loan::Kind::Content, .place = {}, .range = variable.range, .parameter = parameter});
            const Type* type = variable.type;
            if (variable.isAddress && !type->isOwned())
            {
                starts[0][parameter] = {{first}, {first + 1}};
            }
            else if (properties.holdsBorrow(type))
            {
                starts[0][parameter] = {{first + 1}, {first + 1}};
            }
            const Type* followed = reference(type);
            const bool isSeen = followed->isReference() && followed->ownership == Ownership::Borrowed && followed->isMutable;
            if (isSeen || variable.isPlaceOfCaller || (!variable.isAddress && properties.leadsToKeeper(type)))
            {
                alwaysUsed.set(parameter);
            }
        }
        // The structs with what short functions use, and the pointers in them.
        std::set<uint32_t> forFunctions;
        const auto forAssignments = [&](const auto& body)
        {
            for (const GraphBlock& block : graph.blocks)
            {
                for (const Action& action : block.actions)
                {
                    if (action.kind == ActionKind::Assign)
                    {
                        body(action);
                    }
                }
            }
        };
        forAssignments(
            [&](const Action& action)
            {
                if (action.value.kind == ValueKind::Closure && action.value.place.variable != None)
                {
                    forFunctions.insert(action.value.place.variable);
                }
            });
        std::set<uint32_t> captures;
        forAssignments(
            [&](const Action& action)
            {
                if (action.value.kind == ValueKind::Struct && forFunctions.contains(action.place.variable))
                {
                    std::ranges::for_each(action.value.operands, [&](const Operand& operand) { captures.insert(operand.place.variable); });
                }
            });
        for (const GraphBlock& block : graph.blocks)
        {
            for (const Action& action : block.actions)
            {
                const Value& value = action.value;
                const bool isLoan = value.kind == ValueKind::AddressOf || value.kind == ValueKind::Reborrow ||
                    (value.kind == ValueKind::Closure && value.place.variable != None);
                if (action.kind != ActionKind::Assign || !isLoan)
                {
                    continue;
                }
                const Place place = placeOfLoan(value);
                if (needsLoan(place))
                {
                    loanOf[&value] = static_cast<uint32_t>(loans.size());
                    loans.push_back({.kind = Loan::Kind::Place,
                        .place = place,
                        .isMutable = value.isMutable,
                        .range = action.range,
                        .isCapture =
                            value.kind == ValueKind::Closure || (action.place.steps.empty() && captures.contains(action.place.variable))});
                }
            }
        }
    }

    // ---- which variables are used later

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

    static void usePlace(llvm::BitVector& used, const Place& place)
    {
        if (place.variable != None)
        {
            used.set(place.variable);
        }
        for (const Step& step : place.steps)
        {
            if (step.kind == StepKind::Index)
            {
                used.set(step.index);
            }
        }
    }

    static void useOperand(llvm::BitVector& used, const Operand& operand)
    {
        if (operand.kind != Operand::Kind::Constant)
        {
            usePlace(used, operand.place);
        }
    }

    /// Goes back over one step.
    void stepBack(llvm::BitVector& used, const Action& action) const
    {
        const auto target = [&](const Place& place)
        {
            if (place.variable == None)
            {
                return;
            }
            if (place.steps.empty())
            {
                used.reset(place.variable);
                return;
            }
            if (!isInside(place))
            {
                usePlace(used, place);
            }
        };
        switch (action.kind)
        {
        case ActionKind::Assign:
        case ActionKind::Call: target(action.place); break;
        case ActionKind::Assembly: std::ranges::for_each(action.places, target); break;
        case ActionKind::Begin:
        case ActionKind::End: used.reset(action.place.variable); break;
        case ActionKind::Drop:
            if (properties.holdsBorrow(typeOf(graph, action.place)) || !isInside(action.place))
            {
                usePlace(used, action.place);
            }
            break;
        default: break;
        }
        if (action.kind == ActionKind::Assign && action.value.place.variable != None)
        {
            usePlace(used, action.value.place);
        }
        forOperands(action, [&](const Operand& operand) { useOperand(used, operand); });
        used |= alwaysUsed;
    }

    llvm::BitVector usedAtExit(uint32_t block) const
    {
        llvm::BitVector used = usedAfter[block];
        const Exit& exit = graph.blocks[block].exit;
        useOperand(used, exit.operand);
        if (exit.kind == ExitKind::Return)
        {
            used.set(0);
        }
        used |= alwaysUsed;
        return used;
    }

    void findUses()
    {
        usedAfter.assign(graph.blocks.size(), llvm::BitVector(static_cast<unsigned>(graph.variables.size())));
        for (bool isChanged = true; isChanged;)
        {
            isChanged = false;
            for (uint32_t i = static_cast<uint32_t>(graph.blocks.size()); i-- > 0;)
            {
                if (!isReachable[i])
                {
                    continue;
                }
                const auto before = usedAfter[i].count();
                for (const uint32_t next : graph.blocks[i].exit.targets)
                {
                    llvm::BitVector used = usedAtExit(next);
                    for (const Action& action : graph.blocks[next].actions | std::views::reverse)
                    {
                        stepBack(used, action);
                    }
                    usedAfter[i] |= used;
                }
                isChanged |= usedAfter[i].count() != before;
            }
        }
    }

    // ---- what values hold

    /// The loans of what is in a place. `followed` takes up those of the
    /// references on the way there.
    Held read(const Known& known, const Place& place, Set* followed = nullptr) const
    {
        const auto found = known.find(place.variable);
        Held held = found != known.end() && place.global == nullptr ? found->second : Held();
        const Type* type = rootType(place);
        for (const Step& step : place.steps)
        {
            const Type* by = reference(type);
            if (step.kind == StepKind::Follow && !by->isOwned())
            {
                if (by->isRaw())
                {
                    held = {};
                }
                if (followed != nullptr)
                {
                    if (!by->isMutable || by->isRaw())
                    {
                        followed->clear(); // How long the way there lasts does not matter any more.
                    }
                    join(*followed, held.outer);
                }
                held.outer = held.inner;
            }
            type = step.type;
        }
        return held;
    }

    Held read(const Known& known, const Operand& operand) const
    {
        const bool isPlain = operand.kind == Operand::Kind::Constant || !properties.holdsBorrow(operand.type);
        return isPlain ? Held() : read(known, operand.place);
    }

    Held compute(const Known& known, const Value& value) const
    {
        Held result;
        switch (value.kind)
        {
        case ValueKind::AddressOf:
        case ValueKind::Reborrow:
        case ValueKind::Closure:
        {
            if (value.place.variable == None)
            {
                for (const Operand& operand : value.operands)
                {
                    result.add(read(known, operand));
                }
                break;
            }
            Place place = placeOfLoan(value);
            const Held content = read(known, place, &result.outer);
            result.inner = content.all();
            if (value.kind == ValueKind::Closure)
            {
                // To call it is to use everything that it uses.
                join(result.outer, result.inner);
            }
            if (const auto loan = loanOf.find(&value); loan != loanOf.end())
            {
                join(result.outer, {loan->second});
            }
            if (graph.variables[place.variable].isPlaceOfCaller && isInside(place))
            {
                join(result.outer, {loanOfParameter(place.variable, Loan::Kind::Parameter)});
            }
            break;
        }
        case ValueKind::MakeSlice: break;
        default:
            for (const Operand& operand : value.operands)
            {
                result.add(read(known, operand));
            }
        }
        return result;
    }

    uint32_t loanOfParameter(uint32_t variable, Loan::Kind kind) const
    {
        const auto found = std::ranges::find_if(loans, [&](const Loan& loan) { return loan.parameter == variable && loan.kind == kind; });
        return static_cast<uint32_t>(found - loans.begin());
    }

    /// Puts loans into everything that a reference may lead to.
    void store(Known& known, const Set& targets, const Held& held, SourceRange range)
    {
        for (const uint32_t number : targets)
        {
            const Loan& loan = loans[number];
            if (loan.kind != Loan::Kind::Place)
            {
                checkKept(held, loan, range);
                // The variable stands for what the caller sees, and may not outlive what is kept.
                join(known[loan.parameter].inner, held.all());
                continue;
            }
            if (isCapture(graph, loan.place))
            {
                noteMixed(held);
            }
            checkSelf(held, loan.place, range);
            const Type* type = rootType(loan.place);
            Held& root = known[loan.place.variable];
            root.add(held);
            for (const Step& step : loan.place.steps)
            {
                if (leaves(step, type))
                {
                    join(root.inner, held.outer);
                    break;
                }
                type = step.type;
            }
        }
    }

    /// Whether something borrowed can be stored in what a loan is on.
    bool canKeep(const Loan& loan) const
    {
        if (loan.kind == Loan::Kind::Place)
        {
            return loan.isMutable && properties.holdsBorrow(typeOf(graph, loan.place));
        }
        const Variable& variable = graph.variables[loan.parameter];
        const Type* type = reference(variable.type);
        if (loan.kind == Loan::Kind::Parameter)
        {
            return type->isMutable && properties.holdsBorrow(type->element);
        }
        return variable.isAddress && !type->isOwned() ? type->isMutable && properties.leadsToKeeper(type->element)
                                                      : properties.leadsToKeeper(type);
    }

    /// What the places behind some loans hold themselves.
    Set reachedFrom(const Known& known, const Set& first) const
    {
        Set result;
        for (const uint32_t number : first)
        {
            if (const auto found = known.find(variableOf(loans[number])); found != known.end())
            {
                join(result, found->second.all());
            }
        }
        return result;
    }

    static uint32_t variableOf(const Loan& loan) { return loan.kind == Loan::Kind::Place ? loan.place.variable : loan.parameter; }

    /// Who can change a value can also put what it holds into the places that it leads to. That
    /// goes for everything that can be changed through these loans.
    void mix(Known& known, const Set& first, SourceRange range)
    {
        std::vector<uint32_t> variables;
        const auto add = [&](const Set& more)
        {
            for (const uint32_t number : more)
            {
                const Loan& loan = loans[number];
                if (loan.kind == Loan::Kind::Place && loan.isMutable && !std::ranges::contains(variables, loan.place.variable))
                {
                    variables.push_back(loan.place.variable);
                }
            }
        };
        add(first);
        for (size_t i = 0; i < variables.size(); ++i)
        {
            const auto found = known.find(variables[i]);
            if (found == known.end())
            {
                continue;
            }
            Held held = found->second;
            add(held.all());
            const Type* type = reference(graph.variables[variables[i]].type);
            const bool isWhole = graph.captures == nullptr || variables[i] != graph.parameters[0];
            if (isWhole && properties.leadsToKeeper(type))
            {
                if (type->isReference() && !type->isOwned())
                {
                    held.outer = held.inner; // Only what is there, and not the pointer itself.
                }
                mix(known, held, range);
            }
        }
    }

    /// The same for one value and what it holds.
    void mix(Known& known, const Held& held, SourceRange range)
    {
        spread(known, keepers(known, held.all()), {held.all(), held.inner}, range);
    }

    bool isFunction(const Place& place) const { return reference(rootType(place))->is(TypeKind::Function); }

    /// All loans on places that can be changed through some references, and through what those
    /// lead to, however far.
    Set keepers(const Known& known, const Set& first) const
    {
        Set result;
        const auto add = [&](const Set& more)
        {
            for (const uint32_t number : more)
            {
                if (canKeep(loans[number]) && !std::ranges::contains(result, number))
                {
                    result.push_back(number);
                }
            }
        };
        add(first);
        for (size_t i = 0; i < result.size(); ++i)
        {
            const Loan& loan = loans[result[i]];
            if (const auto found = known.find(variableOf(loan)); found != known.end())
            {
                add(found->second.all());
            }
        }
        return result;
    }

    /// Puts loans into the places that belong to the loans in `targets`, but no pointer to a place
    /// into itself: that place cannot be used while there is a pointer that can change it.
    void spread(Known& known, const Set& targets, const Held& held, SourceRange range)
    {
        for (const uint32_t number : targets)
        {
            Held others = held;
            const auto isSelf = [&](uint32_t each)
            {
                return each == number ||
                    (loans[each].kind == Loan::Kind::Place && loans[number].kind == Loan::Kind::Place &&
                        loans[each].place.variable == loans[number].place.variable);
            };
            std::erase_if(others.outer, isSelf);
            std::erase_if(others.inner, isSelf);
            if (!others.empty())
            {
                store(known, {number}, others, range);
            }
        }
    }

    /// Remembers that a short function puts what one variable from outside points to into another.
    void noteMixed(const Held& held)
    {
        for (const uint32_t number : held.all())
        {
            const Loan& loan = loans[number];
            graph.mixesCaptures |= loan.kind == Loan::Kind::Place ? isCapture(graph, loan.place)
                                                                  : graph.captures != nullptr && loan.parameter == graph.parameters[0];
        }
    }

    /// Nothing in the memory of a parameter can point into the same memory.
    void checkSelf(const Held& held, const Place& target, SourceRange range)
    {
        if (isReporting && std::ranges::any_of(held.outer, [&](uint32_t number) { return isInSameMemory(loans[number], target); }))
        {
            complain(range, "an object cannot point into itself, because it may move", "store the index instead")
                .explain("dangling-pointer");
        }
    }

    void write(Known& known, const Place& target, const Held& held, SourceRange range)
    {
        if (target.global != nullptr)
        {
            if (!held.empty())
            {
                complain(range, "a global variable cannot keep this, because it may point to something that ends",
                    "store a copy, such as a 'string' instead of a 'str'")
                    .explain("dangling-pointer");
            }
            return;
        }
        if (target.variable == None)
        {
            return;
        }
        if (target.steps.empty())
        {
            Held kept = held;
            // What was behind the old value is something else now.
            const auto isOld = [&](uint32_t number)
            {
                const Loan& loan = loans[number];
                return loan.kind == Loan::Kind::Place && loan.place.variable == target.variable && !isInside(loan.place);
            };
            std::erase_if(kept.outer, isOld);
            std::erase_if(kept.inner, isOld);
            for (auto& [variable, each] : known)
            {
                std::erase_if(each.outer, isOld);
                std::erase_if(each.inner, isOld);
            }
            known[target.variable] = std::move(kept);
        }
        else if (!held.empty())
        {
            const bool isIn = isInside(target);
            if (graph.variables[target.variable].isPlaceOfCaller && isIn)
            {
                checkKept(held, loans[loanOfParameter(target.variable, Loan::Kind::Parameter)], range);
            }
            if (!isIn)
            {
                if (isCapture(graph, target))
                {
                    noteMixed(held);
                }
                checkSelf(held, target, range);
                Set followed;
                read(known, target, &followed);
                store(known, followed, held, range);
            }
            Held& root = known[target.variable];
            root.add(held);
        }
    }

    /// Something of the caller takes up a reference.
    void checkKept(const Held& held, const Loan& target, SourceRange range)
    {
        if (!isReporting)
        {
            return;
        }
        if (graph.captures != nullptr && target.parameter == graph.parameters[0])
        {
            noteMixed(held);
        }
        for (const uint32_t number : held.all())
        {
            const Loan& loan = loans[number];
            if (loan.kind == Loan::Kind::Place)
            {
                continue; // This is noticed when the place ends.
            }
            const Variable& variable = graph.variables[loan.parameter];
            const Variable& keeper = graph.variables[target.parameter];
            const bool isSame = loan.parameter == target.parameter;
            const std::string name = describe(loan.parameter);
            if (loan.kind == Loan::Kind::Parameter)
            {
                if (variable.isPlaceOfCaller)
                {
                    complain(range, "an object cannot point into itself, because it may move", "store the index instead")
                        .explain("dangling-pointer");
                }
                else
                {
                    const std::string other = describe(target.parameter);
                    complain(range,
                        std::format("{} may end before {}, which would keep a pointer to it", name, other == name ? "another one" : other),
                        std::format("make the parameter a pointer, as in '*{} {}'", toString(variable.type->element), variable.name))
                        .explain("dangling-pointer");
                }
                return;
            }
            const bool isFromOutside = graph.captures != nullptr && target.parameter == graph.parameters[0];
            const bool isThis = keeper.local != nullptr && keeper.local->isThis;
            if (!isSame && (isFromOutside || (isMethodOfInterface && isThis)))
            {
                complain(range,
                    isFromOutside ? std::format("{} may point to something that ends before the variables of this short function", name)
                                  : std::format("{} cannot be kept here, because this method belongs to an interface", name),
                    "store a copy instead")
                    .note(
                        "{}", isFromOutside ? "" : "who calls the method through the interface cannot know that the object keeps a pointer")
                    .explain("dangling-pointer");
                return;
            }
        }
    }

    std::string describe(uint32_t variable) const
    {
        const std::string& name = graph.variables[variable].name;
        return name.empty() ? "a variable from outside" : std::format("'{}'", name);
    }

    // ---- the rules

    Report complain(SourceRange range, std::string message, std::string hint) const
    {
        return isReporting ? report(graph, range, std::move(message), std::move(hint)) : Report();
    }

    enum class Access : uint8_t
    {
        Read,
        Lend, ///< To someone who may change it
        Write,
        Move,
        Drop,
        End,
    };

    /// Checks something that happens to a place against the loans that
    /// variables hold which are used later.
    void access(const Known& known, const llvm::BitVector& later, const Place& where, Access kind, SourceRange range) const
    {
        if (!isReporting || where.variable == None || where.global != nullptr)
        {
            return;
        }
        const Place place = simple(where);
        for (const auto& [variable, held] : known)
        {
            if (!later.test(variable))
            {
                continue;
            }
            for (const Set* set : {&held.outer, &held.inner})
            {
                for (const uint32_t number : *set)
                {
                    const Loan& loan = loans[number];
                    if (loan.kind != Loan::Kind::Place || (kind == Access::Read && !loan.isMutable))
                    {
                        continue;
                    }
                    const Overlap found = overlap(place, loan.place);
                    if (found == Overlap::None || (found == Overlap::Behind && kind != Access::Lend && kind != Access::Read))
                    {
                        continue;
                    }
                    conflict(place, kind, loan, variable, range);
                    return;
                }
            }
        }
    }

    void conflict(const Place& place, Access kind, const Loan& loan, uint32_t holder, SourceRange range) const
    {
        // The checker makes such variables for loops, and nobody else can write a name like that.
        const auto isOfLoop = [&](uint32_t variable) { return graph.variables[variable].name.starts_with("iterator #"); };
        const std::string name = isOfLoop(place.variable)
            ? "the iterator of this loop"
            : quotedName(graph, kind == Access::End ? Place{place.variable, nullptr, {}} : place);
        const std::string by = isOfLoop(holder) ? "" : graph.variables[holder].name;
        const std::string holderName = by.empty() ? "" : std::format("'{}'", by);
        const std::optional<SourceRange> use = findUse(holder);
        const std::string useText = by.empty() ? "it is still used here" : std::format("{} is still used here", holderName);
        // The place where it is used, unless that is the place of the error or of the loan itself.
        const auto showUse = [&](Report report)
        {
            const bool isElsewhere = use && !(use->begin == range.begin && use->end == range.end) &&
                !(use->begin <= loan.range.begin && use->end >= loan.range.end) && use->end > use->begin;
            if (isElsewhere)
            {
                report.at(*use, useText);
            }
        };
        if (kind == Access::End)
        {
            if (holder == 0)
            {
                complain(loan.range, std::format("the result would point to {}, which ends with the function", name),
                    "return the value itself instead of a pointer to it")
                    .note("a variable of a function is released when the function returns, so nothing can point to it afterwards")
                    .explain("dangling-pointer");
                return;
            }
            const bool isKeeper = alwaysUsed.test(holder);
            if (graph.variables[place.variable].name.empty())
            {
                complain(loan.range, "this points to a value that ends with this statement",
                    isKeeper ? "store a copy instead" : "store the value in a variable first, and point to that variable")
                    .explain("dangling-pointer");
                return;
            }
            showUse(complain(loan.range,
                isKeeper ? std::format("{} ends before {}, which would keep a pointer to it", name, holderName)
                         : std::format("{} ends before the last use of a pointer to it", name),
                isKeeper ? "store a copy instead"
                         : std::format("declare {} before the block, so that it lives as long as the pointer", name))
                        .explain("dangling-pointer"));
            return;
        }
        const uint32_t line = lineOf(graph, loan.range);
        const std::string where = line == lineOf(graph, range) ? "in the same line" : std::format("in line {}", line);
        const std::string_view what = kind == Access::Read ? "used"
            : kind == Access::Lend                         ? "changed"
            : kind == Access::Write                        ? "changed"
            : kind == Access::Move                         ? "moved"
                                                           : "replaced";
        const std::string holding = by.empty() ? "the last use of the pointer" : std::format("the last use of {}", holderName);
        Report report = complain(range,
            std::format(
                "{} cannot be {} here, because it is {} {}", name, what, loan.isMutable ? "borrowed with 'var'" : "borrowed", where),
            isOfLoop(holder) ? "do this after the loop, or let the loop go through a copy, as in 'list.toList()'"
                : use        ? std::format("do this after {}, or use a copy there", holding)
                             : "");
        report.at(loan.range,
            isOfLoop(holder) ? "the loop goes through it here"
                : by.empty() ? "it is borrowed here"
                             : std::format("{} borrows it here", holderName));
        showUse(report);
        report
            .note("{}",
                loan.isMutable ? "while a pointer can change a value, nothing else can use the value"
                               : "while something points to a value, the value cannot change, move or end")
            .explain("borrow-conflict");
    }

    /// The next use of a variable behind the step that is being checked.
    std::optional<SourceRange> findUse(uint32_t variable) const
    {
        std::vector<bool> isVisited(graph.blocks.size());
        std::deque<std::pair<uint32_t, size_t>> open{{reportBlock, reportAction + 1}};
        while (!open.empty())
        {
            const auto [at, first] = open.front();
            open.pop_front();
            const GraphBlock& block = graph.blocks[at];
            bool isOver = false;
            for (size_t i = first; i < block.actions.size() && !isOver; ++i)
            {
                llvm::BitVector used(static_cast<unsigned>(graph.variables.size()));
                used.set(variable);
                llvm::BitVector unused(static_cast<unsigned>(graph.variables.size()));
                stepBack(unused, block.actions[i]);
                if (unused.test(variable) && !alwaysUsed.test(variable))
                {
                    return block.actions[i].range;
                }
                stepBack(used, block.actions[i]);
                isOver = !used.test(variable);
            }
            if (isOver)
            {
                continue;
            }
            if (block.exit.operand.place.variable == variable && block.exit.operand.kind != Operand::Kind::Constant)
            {
                return block.exit.range;
            }
            for (const uint32_t next : block.exit.targets)
            {
                if (!isVisited[next])
                {
                    isVisited[next] = true;
                    open.emplace_back(next, 0);
                }
            }
        }
        return std::nullopt;
    }

    void apply(Known& known, const Action& action, const llvm::BitVector& later)
    {
        checkOperands(known, action, later);
        const Value& value = action.value;
        switch (action.kind)
        {
        case ActionKind::Assign:
        {
            if (value.place.variable != None)
            {
                const bool isLoan =
                    value.kind == ValueKind::AddressOf || value.kind == ValueKind::Reborrow || value.kind == ValueKind::Closure;
                const Place place = isLoan ? placeOfLoan(value) : simple(value.place);
                access(known, later, place, isLoan && value.isMutable ? Access::Lend : Access::Read, action.range);
            }
            const Held held = compute(known, value);
            if (value.kind == ValueKind::Reborrow && value.isMutable && isThroughShared(value.place))
            {
                checkShared(value, action.range);
            }
            if (value.kind == ValueKind::Closure && value.place.variable != None && mixesCaptures(*value.function))
            {
                // It does so when it is called, which can be at any time from here on.
                const Held captured = read(known, Place{value.place.variable, nullptr, {}});
                spread(known, keepers(known, captured.all()), {captured.inner, captured.inner}, action.range);
            }
            const Type* type = typeOf(graph, action.place);
            const bool isHidden =
                value.kind == ValueKind::Closure || (value.kind == ValueKind::Convert && value.conversion == Conversion::Implement);
            if (isHidden && value.type->isOwned() && !held.empty())
            {
                complain(action.range, std::format("this would hide that '{}' points to something that may end", toString(value.type)),
                    "use a copy instead")
                    .explain("dangling-pointer");
            }
            change(known, later, action, properties.holdsBorrow(type) ? held : Held());
            break;
        }
        case ActionKind::Call: apply(known, action, action.call[0], later); break;
        case ActionKind::Assembly:
            for (const Place& place : action.places)
            {
                access(known, later, place, Access::Write, action.range);
            }
            break;
        case ActionKind::Drop:
            access(known, later, action.place, action.isLast ? Access::End : Access::Drop, action.range);
            if (action.place.variable != None && properties.keepsAtEnd(typeOf(graph, action.place)))
            {
                mix(known, read(known, action.place), action.range);
            }
            break;
        case ActionKind::ReleaseMemory: access(known, later, action.place, action.isLast ? Access::End : Access::Drop, action.range); break;
        case ActionKind::Begin: known.erase(action.place.variable); break;
        case ActionKind::End:
            access(known, later, action.place, Access::End, action.range);
            known.erase(action.place.variable);
            break;
        default: break;
        }
    }

    bool mixesCaptures(const Function& function) const
    {
        const auto found = graphs.find(&function);
        return found == graphs.end() || found->second == nullptr || found->second->mixesCaptures;
    }

    /// Reports a second reference that could change something, next to the one that is shared.
    void checkShared(const Value& value, SourceRange range) const
    {
        const std::string name = quotedName(graph, value.place);
        if (reference(value.type)->is(TypeKind::Function))
        {
            complain(range, std::format("{} can change its variables, but it can only be read here", name),
                "reach it through something that can be changed, such as a parameter with 'var' or a method that ends with 'var'")
                .explain("immutable");
            return;
        }
        complain(range, std::format("{} can only be read here, because it is reached through a pointer that can only read", name),
            "reach it through something that can be changed, such as a parameter with 'var' or a method that ends with 'var'")
            .note("others may reach it in the same way, and then two pointers could change the same value")
            .explain("immutable");
    }

    /// A place gets a new value.
    void change(Known& known, const llvm::BitVector& later, const Action& action, const Held& held)
    {
        const Place place = simple(action.place);
        if (place.variable == None && place.global == nullptr)
        {
            return;
        }
        if (place.variable != None)
        {
            const bool isWhole = place.steps.empty();
            llvm::BitVector others = later;
            if (isWhole)
            {
                others.reset(place.variable);
            }
            access(known, others, place, Access::Write, action.range);
        }
        write(known, place, held, action.range);
    }

    void checkOperands(const Known& known, const Action& action, const llvm::BitVector& later) const
    {
        if (!isReporting)
        {
            return;
        }
        llvm::BitVector together = later;
        forOperands(action, [&](const Operand& operand) { useOperand(together, operand); });
        forOperands(action,
            [&](const Operand& operand)
            {
                if (operand.kind == Operand::Kind::Copy)
                {
                    access(known, later, operand.place, Access::Read, action.range);
                }
                else if (operand.kind == Operand::Kind::Move && operand.place.variable != None)
                {
                    // Nothing else in this step may point to it either.
                    const bool isPlain = operand.place.steps.empty() && graph.variables[operand.place.variable].name.empty();
                    llvm::BitVector others = isPlain ? later : together;
                    others.reset(operand.place.variable);
                    access(known, others, operand.place, Access::Move, action.range);
                    checkMove(known, operand.place, action.range);
                }
            });
    }

    /// What a variable points to in itself does not move along with it.
    void checkMove(const Known& known, const Place& place, SourceRange range) const
    {
        const auto found = known.find(place.variable);
        if (found == known.end() || !place.steps.empty())
        {
            return;
        }
        const auto isSelf = [&](uint32_t number) {
            return loans[number].kind == Loan::Kind::Place && loans[number].place.variable == place.variable &&
                isInside(loans[number].place);
        };
        if (std::ranges::any_of(found->second.outer, isSelf) || std::ranges::any_of(found->second.inner, isSelf))
        {
            complain(range, std::format("{} cannot be moved, because it points into itself", quotedName(graph, place)),
                "store the index instead of the pointer")
                .explain("dangling-pointer");
        }
    }

    void apply(Known& known, const Action& action, const Call& call, const llvm::BitVector& later)
    {
        Held result;
        std::vector<Held> held;
        std::ranges::transform(call.arguments, std::back_inserter(held), [&](const Operand& operand) { return read(known, operand); });
        const auto isAddress = [&](size_t i)
        {
            const Function* function = call.function;
            const bool isMade = function != nullptr && function->made != nullptr; // Before 'this' is the new object.
            const bool hasSelf = call.isConstruction || (function != nullptr && function->self != nullptr);
            const size_t first = isMade ? function->self != nullptr ? 2 : 1 : hasSelf ? 1 : 0;
            if (i < first)
            {
                return call.isConstruction || function->self->mode != PassMode::Take;
            }
            const size_t index = i - first;
            if (call.kind == CallKind::Glue)
            {
                return true;
            }
            const Type* type = function != nullptr ? function->type
                : call.callee.type->isNullable()   ? call.callee.type->element
                                                   : call.callee.type;
            return index < type->parameters.size() && Properties::isByAddress(type->parameters[index], type->modes[index]);
        };
        for (const ResultSource& source : call.sources)
        {
            const size_t i = static_cast<size_t>(source.parameter);
            if (i >= held.size())
            {
                continue;
            }
            const Held& argument = held[i];
            if (!isAddress(i))
            {
                join(result.outer, argument.all());
            }
            else
            {
                join(result.outer, argument.inner);
                if (source.isPlace)
                {
                    join(result.outer, argument.outer);
                }
            }
            join(result.inner, argument.inner);
        }
        if (call.kind == CallKind::Pointer)
        {
            const Held callee = read(known, call.callee);
            join(result.outer, callee.all());
            join(result.inner, callee.inner);
        }
        // A short function may put what it uses into its arguments, but no pointer to its own variables.
        Held callee;
        if (call.kind == CallKind::Pointer)
        {
            callee = read(known, call.callee);
            const auto isOwn = [&](uint32_t number)
            { return loans[number].isCapture || (loans[number].kind == Loan::Kind::Place && isFunction(loans[number].place)); };
            std::erase_if(callee.outer, isOwn);
            std::erase_if(callee.inner, isOwn);
        }
        // Whatever can keep references may keep those of all other arguments.
        for (size_t i = 0; i < held.size() && call.kind != CallKind::Glue; ++i)
        {
            const Type* type = call.arguments[i].type;
            if (type == nullptr)
            {
                continue;
            }
            const Type* followed = reference(type);
            const bool isBorrowed = followed->isReference() && !followed->isOwned();
            if (isBorrowed &&
                (!followed->isMutable || followed->is(TypeKind::Function) || followed->isRaw() || followed->element == nullptr))
            {
                continue;
            }
            mix(known, held[i].all(), action.range);
            const bool isKeeper = isBorrowed && properties.holdsBorrow(followed->element);
            const bool isLeading = properties.leadsToKeeper(isBorrowed ? followed->element : type);
            if (isLeading)
            {
                noteMixed(held[i]);
            }
            if (!isBorrowed && isLeading)
            {
                mix(known, held[i], action.range);
            }
            if (!isKeeper && !isLeading)
            {
                continue;
            }
            Held more = callee;
            for (size_t k = 0; k < held.size(); ++k)
            {
                if (k != i)
                {
                    join(more.outer, isAddress(k) ? held[k].inner : held[k].all());
                    join(more.inner, held[k].inner);
                }
            }
            const Set behind = !isLeading ? Set() : keepers(known, isBorrowed ? reachedFrom(known, held[i].outer) : held[i].all());
            if (isKeeper && !more.empty())
            {
                store(known, held[i].outer, more, action.range);
            }
            spread(known, behind, more, action.range);
        }
        const bool holds = action.place.variable != None && properties.holdsBorrow(typeOf(graph, action.place));
        change(known, later, action, holds ? result : Held());
    }

    void checkResult(const Known& known)
    {
        const auto found = known.find(0);
        if (found == known.end())
        {
            return;
        }
        const Function& function = *graph.function;
        const size_t first = function.self != nullptr ? 1 : 0;
        for (const uint32_t number : found->second.all())
        {
            const Loan& loan = loans[number];
            if (loan.kind == Loan::Kind::Place)
            {
                continue;
            }
            const auto position = static_cast<size_t>(std::ranges::find(graph.parameters, loan.parameter) - graph.parameters.begin());
            const Variable& variable = graph.variables[loan.parameter];
            if (graph.captures != nullptr)
            {
                // Who calls it knows what the short function points to.
                const bool isGood = position == 0 ? loan.kind == Loan::Kind::Content || graph.ownsCaptures : true;
                if (!isGood)
                {
                    complain(resultRange(number), "the result of this short function would point to its own variables",
                        "return the value itself, or a copy")
                        .explain("dangling-pointer");
                }
                continue;
            }
            const int parameter = static_cast<int>(position) - static_cast<int>(first);
            const bool isGood = function.sources.empty() ||
                std::ranges::any_of(function.sources, [&](const ResultSource& source)
                    { return source.parameter == parameter && (source.isPlace || loan.kind == Loan::Kind::Content); });
            if (isGood)
            {
                continue;
            }
            const bool isThis = variable.local != nullptr && variable.local->isThis;
            const std::string name = isThis ? "this" : variable.name;
            if (loan.kind == Loan::Kind::Parameter && variable.type->isOwned())
            {
                continue;
            }
            complain(resultRange(number), std::format("the result may point into '{}', but the function does not say so", name),
                std::format("write 'from {}' after its parameters", name))
                .note("'from' tells the caller how long the result can be used")
                .explain("missing-from");
        }
    }

    /// Where the result got a loan.
    SourceRange resultRange(uint32_t number) const
    {
        for (uint32_t i = 0; i < graph.blocks.size(); ++i)
        {
            for (const Action& action : graph.blocks[i].actions)
            {
                if (action.place.variable == 0 && (action.kind == ActionKind::Assign || action.kind == ActionKind::Call) &&
                    isReachable[i] && resultLoans.contains({&action, number}))
                {
                    return action.range;
                }
            }
        }
        return loans[number].range;
    }

    /// Which steps gave a loan to the result.
    std::set<std::pair<const Action*, uint32_t>> resultLoans;

    void runBlock(uint32_t block, Known& known)
    {
        const std::vector<Action>& actions = graph.blocks[block].actions;
        // What is used after each step, from the back.
        std::vector<llvm::BitVector> later(actions.size());
        llvm::BitVector used = usedAtExit(block);
        for (size_t i = actions.size(); i-- > 0;)
        {
            later[i] = used;
            stepBack(used, actions[i]);
        }
        reportBlock = block;
        for (size_t i = 0; i < actions.size(); ++i)
        {
            reportAction = i;
            apply(known, actions[i], later[i]);
            if (actions[i].place.variable == 0)
            {
                for (const uint32_t number : known[0].all())
                {
                    resultLoans.insert({&actions[i], number});
                }
            }
        }
    }

    void flow()
    {
        std::vector<bool> isVisited(graph.blocks.size());
        std::vector<uint32_t> open{0};
        while (!open.empty())
        {
            const uint32_t block = open.back();
            open.pop_back();
            isVisited[block] = true;
            Known known = starts[block];
            runBlock(block, known);
            std::erase_if(known, [&](const auto& each)
                { return each.second.empty() || !(usedAfter[block].test(each.first) || alwaysUsed.test(each.first)); });
            for (const uint32_t next : graph.blocks[block].exit.targets)
            {
                Known& start = starts[next];
                bool isChanged = !isVisited[next];
                for (const auto& [variable, held] : known)
                {
                    Held& target = start[variable];
                    Held merged = target;
                    merged.add(held);
                    if (merged != target)
                    {
                        target = std::move(merged);
                        isChanged = true;
                    }
                }
                if (isChanged && !std::ranges::contains(open, next))
                {
                    open.push_back(next);
                }
            }
        }
        isReporting = true;
        for (uint32_t i = 0; i < graph.blocks.size(); ++i)
        {
            if (!isReachable[i])
            {
                continue;
            }
            Known known = starts[i];
            runBlock(i, known);
            if (graph.blocks[i].exit.kind == ExitKind::Return)
            {
                checkResult(known);
            }
        }
    }
};

} // namespace

void checkLoans(Properties& properties, Graph& graph, const Builder::Graphs& graphs, const std::set<const Function*>& methods)
{
    LoanCheck(properties, graph, graphs, methods.contains(graph.function)).run();
}

} // namespace tempra
