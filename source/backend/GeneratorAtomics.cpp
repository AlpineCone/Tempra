#include "backend/Generator.h"

#include <bit>
#include <string_view>

namespace tempra
{

using Code = llvm::Value;

bool Generator::defineAtomic(const Function& function)
{
    if (function.module == nullptr || !function.module->isLibrary || function.module->name != "std.atomics" ||
        function.declaration == nullptr)
    {
        return false;
    }
    const std::string_view name = function.declaration->name.text;
    const bool isLoad = name == "loadInOrder";
    const bool isStore = name == "storeInOrder";
    const bool isExchange = name == "exchangeInOrder";
    const bool isAdd = name == "addInOrder";
    const bool isComparing = name == "exchangeExpected";
    if (!isLoad && !isStore && !isExchange && !isAdd && !isComparing)
    {
        return false;
    }
    using enum llvm::AtomicOrdering;
    const uint64_t number = isComparing ? 2 : function.arguments[1].value->integer->getZExtValue();
    const llvm::AtomicOrdering order = number == 0 ? Monotonic
        : number == 2                              ? SequentiallyConsistent
        : isLoad                                   ? Acquire
        : isStore                                  ? Release
                                                   : AcquireRelease;
    const Type* type = function.arguments[0].type;
    // These instructions work on whole bytes.
    llvm::Type* unit = builder.getIntNTy(static_cast<unsigned>(sizeOf(type) * 8));
    const llvm::Align alignment(std::bit_ceil(sizeOf(type)));
    const auto given = [&](size_t i) -> Code*
    {
        const uint32_t parameter = graph->parameters[i];
        Code* place = places[parameter];
        const bool isAddress = i == 0 || graph->variables[parameter].isAddress;
        Code* value = isAddress ? builder.CreateAlignedLoad(builder.getPtrTy(), place, llvm::Align(program.types.addressSize())) : place;
        return i == 0 ? value : builder.CreateAlignedLoad(unit, value, alignment);
    };
    Code* place = given(0);
    if (isStore)
    {
        builder.CreateAlignedStore(given(1), place, alignment)->setAtomic(order);
        return true;
    }
    Code* result = nullptr;
    if (isLoad)
    {
        llvm::LoadInst* read = builder.CreateAlignedLoad(unit, place, alignment);
        read->setAtomic(order);
        result = read;
    }
    else if (isComparing)
    {
        result = builder.CreateExtractValue(builder.CreateAtomicCmpXchg(place, given(1), given(2), alignment, order, order), 0);
    }
    else
    {
        result = builder.CreateAtomicRMW(isAdd ? llvm::AtomicRMWInst::Add : llvm::AtomicRMWInst::Xchg, place, given(1), alignment, order);
    }
    builder.CreateAlignedStore(result, places[0], alignment);
    return true;
}

} // namespace tempra
