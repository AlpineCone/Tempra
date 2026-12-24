#include "comptime/Interpreter.h"

#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace tempra
{

uintptr_t stackAddress()
{
#ifdef _MSC_VER
    return reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
#else
    return reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
#endif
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
