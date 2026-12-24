#include "comptime/Interpreter.h"

namespace tempra
{

uintptr_t stackAddress()
{
    const char here = 0;
    return reinterpret_cast<uintptr_t>(&here);
}

Evaluation evaluate(Program&, const Expr&, const PrepareFunction&)
{
    return {.status = Evaluation::Status::Failed, .problem = "the compiler cannot run code while compiling yet", .trace = {}};
}

Evaluation execute(Program&, const Function&, const PrepareFunction&)
{
    return {.status = Evaluation::Status::Failed, .problem = "the compiler cannot run code while compiling yet", .trace = {}};
}

} // namespace tempra
