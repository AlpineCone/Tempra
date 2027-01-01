#pragma once

#include "middle/Writer.h"
#include "semantic/Layout.h"

#include <llvm/ADT/STLFunctionalExtras.h>

#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace tempra
{

/// Turns the checked body of a function into a graph.
class Builder : Writer
{
public:
    /// Takes the graphs of the short functions that are found on the way.
    using Graphs = std::map<const Function*, std::unique_ptr<Graph>>;

    Builder(Program& program, Properties& properties, Graphs& graphs) : Writer(program, properties), graphs(graphs) {}

    std::unique_ptr<Graph> build(const Function& function);

private:
    Graphs& graphs;
    const Function* function = nullptr;

    /// Something that has to happen when a scope ends.
    struct Entry
    {
        enum class Kind : uint8_t
        {
            Variable,
            Defer,
            ErrorDefer,
            /// The parts of `this` that a constructor has made when it fails.
            Unfinished,
        };
        Kind kind = Kind::Variable;
        uint32_t variable = None;
        const Stmt* body = nullptr;
        const Local* value = nullptr; ///< The value that an expression uses several times.
    };

    struct Loop
    {
        const Stmt* stmt;
        uint32_t next; ///< Where `continue` goes.
        uint32_t end; ///< Where `break` goes.
        size_t depth; ///< How many scopes are around it.
    };

    std::vector<std::vector<Entry>> scopes;
    std::vector<Loop> loops;
    std::map<const Local*, uint32_t> variables;
    std::map<const Local*, uint32_t> captured; ///< Numbers of what a short function uses.
    std::vector<bool> isCaptureChanged;
    uint32_t environment = None;
    /// Places that were computed before, and must not be computed twice.
    std::map<const Expr*, Place> knownPlaces;
    bool isBaseMade = false; ///< Whether `this` of a constructor has the parts of its base class.

    // ---- variables and scopes
    /// A variable without a name that ends with the scope.
    Place temporary(const Type* type);
    void begin(uint32_t variable);
    void endLater(uint32_t variable);
    uint32_t declareLocal(const Local& local);

    uint32_t partEnd = UINT32_MAX; ///< Where the names end that are declared now.

    void push() { scopes.emplace_back(); }

    void pop();
    /// Writes what happens when the scopes from `depth` on are left.
    void leave(size_t depth, bool isError);
    void end(const Entry& entry, bool isError);

    template <typename Body>
    void inScope(const Body& body)
    {
        push();
        body();
        pop();
    }

    // ---- places and values
    static bool isPlace(const Expr& expr);
    static bool isCalm(const Expr& expr);
    /// Whether an expression only finds the way to something that is lent, and
    /// may do that after the later arguments of a call. `isSteady` says that
    /// they change nothing.
    static bool leadsTo(const Expr& expr, bool isSteady);
    /// The place that an expression names, or a new one with its value.
    Place place(const Expr& expr);
    Place placeOf(const Local& local);
    Place element(const Expr& expr);
    /// Notes that a place is changed, or lent to someone who may change it.
    void noteChange(const Place& place);
    /// Computes a value and puts it into a place that has none yet.
    void into(const Place& target, const Expr& expr);
    void compute(const Place& target, const Expr& expr);
    /// A value as an operand.
    Operand operand(const Expr& expr);
    /// Several values, computed from left to right.
    std::vector<Operand> operands(const std::vector<const Expr*>& exprs);
    std::vector<Operand> operands(List<Expr*> exprs);
    Operand read(const Place& place);
    Operand keep(Operand value);
    /// A borrowed reference made from one that may be owned.
    Operand lend(const Expr& expr, bool isMutable, const Type* type);
    Operand lend(const Place& place, bool isMutable, const Type* type);
    Operand addressOf(const Place& place, bool isMutable, const Type* type = nullptr);

    // ---- expressions
    void condition(const Expr& expr, uint32_t whenTrue, uint32_t whenFalse);
    /// Whether a condition gives names to data, so that these need a scope around what follows.
    static bool hasNames(const Expr& expr);
    /// A condition whose names stay in the scopes that are open now, down to `depth`. These have
    /// ended on the way to `whenFalse`.
    void decide(const Expr& expr, uint32_t whenTrue, uint32_t whenFalse, size_t depth);
    /// `val found = find(x)` in a condition. `fail` writes what happens at `failed`.
    void nameValue(const Expr& expr, uint32_t whenTrue, uint32_t failed, llvm::function_ref<void()> fail);
    void convert(const Place& target, const Expr& expr);
    void binary(const Place& target, const Expr& expr);
    void compare(const Place& target, const Expr& expr);
    void callFunction(const Place& target, const Expr& expr);
    void construct(const Place& target, const Expr& expr);
    /// Calls the constructor for memory whose address is known, and checks
    /// whether it failed. Then `whenFailed` gets the error.
    template <typename Failed>
    void constructAt(const Place& object, const Expr& expr, const Failed& whenFailed);
    /// Reports a short function that changes something and runs on several threads.
    void checkShared(const Function* target, List<Expr*> items);
    std::vector<Operand> arguments(const Function* target, const Type* type, List<Expr*> items, Operand* self, const Place* changedSelf);
    void makeNew(const Place& target, const Expr& expr);
    void closure(const Place& target, const Expr& expr);
    void switchOver(const Place& target, const Expr& expr);
    /// The same, one case after the other, for patterns inside of others and cases with a condition.
    void switchInOrder(const Place& target, const Expr& expr, const Place& subject, uint32_t after);
    /// What an arm does once it is clear that it matches.
    void runBranch(const Place& target, const Expr& expr, const SwitchBranch& branch, const Place& subject);
    /// Goes to `whenOther` if the value does not match, and goes on here if it does.
    void testCase(const Expr& subjectExpr, const Place& subject, const SwitchCase& tested, uint32_t whenOther);
    void testParts(const Place& subject, List<SwitchPart> parts, uint32_t whenOther);
    Place compareNumber(const Place& number, const llvm::APSInt& bound, BinaryOperator op);
    Place compareText(const Expr& subject, const Place& place, Expr* text);
    /// Which variant the enum at a place has.
    Place askTag(const Place& place);
    /// Declares the names of an arm. If the subject is not kept, the arm takes all of its data.
    void bind(List<SwitchBinding> bindings, List<SwitchPart> parts, const Place& subject, bool isKept);
    void bindOne(const SwitchBinding& binding, const Place& data);
    /// Takes the data out of an enum that came only for this: the subject, or the part `number`.
    void takeData(List<SwitchBinding> bindings, List<SwitchPart> parts, const Place& whole, uint32_t number);
    /// A name that stands for a place, which somebody else owns.
    uint32_t declareAlias(const Local& local, const Place& place);
    Place dataOf(const Place& whole, uint32_t variant, uint32_t index);
    /// Where the part `number` is, if the part `from` is at `place`. The subject is part 0.
    Place partOf(const Place& place, List<SwitchPart> parts, uint32_t number, uint32_t from = 0);
    void attempt(const Place& target, const Expr& expr);
    void handle(const Place& target, const Expr& expr);
    /// Leaves the function with an error.
    void failWith(Operand error);

    // ---- statements
    void statement(const Stmt& stmt);
    void unpack(const Stmt& stmt);
    void localStatement(const Stmt& stmt);
    void assignStatement(const Stmt& stmt);
    void ifStatement(const Stmt& stmt);
    void whileStatement(const Stmt& stmt);
    /// Runs `round` for the numbers from `counter` up to `last`, in the steps and the direction
    /// of the loop. It finds the number in `counter`.
    void countedLoop(const Stmt& stmt, const Type* type, const Place& counter, const Place& last, bool isInclusive, llvm::function_ref<void()> round);
    void rangeLoop(const Stmt& stmt);
    void elementLoop(const Stmt& stmt);
    void returnStatement(const Stmt& stmt);
    void assembly(const Stmt& stmt);
    void startConstructor();
    void finishFunction();
};

} // namespace tempra
