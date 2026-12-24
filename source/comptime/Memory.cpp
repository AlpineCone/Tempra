#include "comptime/Memory.h"

#include <algorithm>

namespace tempra
{

uint8_t* Memory::at(Address address, uint64_t size, bool isWritten)
{
    const auto stop = [&](Problem found) -> uint8_t*
    {
        problem = found;
        return nullptr;
    };
    if (isOnStack(address))
    {
        const uint64_t offset = address - stackStart;
        return offset + size <= used ? stack.data() + offset : stop(Problem::Gone);
    }
    if (address == 0)
    {
        return stop(Problem::Null);
    }
    uint64_t offset = 0;
    const Object* object = find(address, offset);
    if (object == nullptr)
    {
        return stop(address >= heapStart && address < nextObject ? Problem::Gone : Problem::Nowhere);
    }
    if (object->bytes == nullptr)
    {
        return stop(Problem::Changing);
    }
    if (offset > object->size || size > object->size - offset)
    {
        return stop(Problem::PastEnd);
    }
    return isWritten && object->isReadOnly ? stop(Problem::ReadOnly) : object->bytes.get() + offset;
}

Address Memory::create(uint64_t size, uint64_t alignment, bool isReadOnly)
{
    const Address address = (nextObject + alignment - 1) / alignment * alignment;
    nextObject = address + size + space;
    Object& made = objects[address];
    made.bytes = std::make_unique<uint8_t[]>(size);
    made.size = size;
    made.alignment = alignment;
    made.isReadOnly = isReadOnly;
    heapSize += size;
    return address;
}

Object* Memory::find(Address address, uint64_t& offset)
{
    if (last.second != nullptr && address >= last.first && address - last.first <= last.second->size)
    {
        offset = address - last.first;
        return last.second;
    }
    auto next = objects.upper_bound(address);
    if (next == objects.begin())
    {
        return nullptr;
    }
    --next;
    offset = address - next->first;
    if (offset > next->second.size)
    {
        // Close behind an object, it probably belongs to that one.
        return offset <= next->second.size + space ? &next->second : nullptr;
    }
    last = {next->first, &next->second};
    return &next->second;
}

bool Memory::release(Address address)
{
    const auto found = objects.find(address);
    if (found == objects.end() || !found->second.isAllocated)
    {
        return false;
    }
    heapSize -= found->second.size;
    objects.erase(found);
    last = {};
    return true;
}

Address Memory::handle(Handle::Kind kind, const void* what)
{
    const auto [found, isNew] = handleOf.try_emplace({kind, what}, handleStart + handles.size() * 16);
    if (isNew)
    {
        handles.push_back({kind, what});
    }
    return found->second;
}

const Handle* Memory::handleAt(Address address) const
{
    const uint64_t index = (address - handleStart) / 16;
    return address >= handleStart && index < handles.size() && address % 16 == 0 ? &handles[index] : nullptr;
}

bool Memory::reserve(Address end)
{
    const uint64_t size = end - stackStart;
    if (size > largestStack)
    {
        return false;
    }
    if (size > stack.size())
    {
        stack.resize(std::max<uint64_t>(size, std::max<uint64_t>(stack.size() * 2, 4096)));
    }
    return true;
}

} // namespace tempra
