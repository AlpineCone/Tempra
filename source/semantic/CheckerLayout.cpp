#include "semantic/Checker.h"

namespace tempra
{

Expr* Checker::place(Expr* expr, SourceRange range)
{
    expr->range = range;
    return expr;
}

Layout Checker::layoutOf(const Type* type)
{
    if (!layouts.resolve)
    {
        layouts.resolve = [this](const Type* found)
        {
            if (found->is(TypeKind::Enum))
            {
                resolveEnum(*found->enumeration);
            }
            else
            {
                resolveStruct(*found->structure);
            }
        };
    }
    layouts.isComplete = structsDone;
    return layouts.of(type);
}

} // namespace tempra
