#pragma once

#include "middle/Graph.h"
#include "middle/Properties.h"

#include <utility>
#include <vector>

namespace tempra
{

/// Writes a graph, step by step.
class Writer
{
protected:
    Writer(Program& program, Properties& properties) : program(program), properties(properties) {}

    Program& program;
    Properties& properties;
    Graph* graph = nullptr;
    uint32_t current = 0; ///< The block that is being written.
    SourceRange here; ///< The code that is being turned into steps.

    // ---- blocks and steps
    uint32_t newBlock();
    void enter(uint32_t block) { current = block; }
    Action& add(ActionKind kind, Place place = {});
    void assign(Place place, Value value);
    void finish(ExitKind kind, std::vector<uint32_t> targets = {}, Operand operand = {});
    void jump(uint32_t block) { finish(ExitKind::Goto, {block}); }

    // ---- variables
    uint32_t declare(Variable variable);
    /// A variable without a name that needs no end.
    Place fresh(const Type* type);

    // ---- places and values
    static Place variablePlace(uint32_t variable);
    static Place with(Place place, Step step);
    static Place follow(Place place, const Type* reference);
    const Type* typeOf(const Place& place) const { return tempra::typeOf(*graph, place); }
    static Operand constant(const Expr& expr);
    Operand number(uint64_t value, const Type* type);
    Operand null(const Type* optional);
    static Operand copy(const Place& place, const Type* type);
    static Operand move(const Place& place, const Type* type);
    static Value value(ValueKind kind, const Type* type, std::vector<Operand> operands = {});
    /// A new variable with a value that is computed from numbers.
    Place calculate(BinaryOperator op, const Type* type, Operand left, Operand right);
    /// A new bool or number that tells something about a place.
    Place ask(ValueKind kind, const Type* type, const Place& about);
    /// Goes on in one of two new blocks.
    std::pair<uint32_t, uint32_t> branch(const Place& condition);
};

} // namespace tempra
