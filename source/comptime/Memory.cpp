#include "comptime/Memory.h"

#include <algorithm>
#include <cstring>

namespace tempra
{

Memory::Memory(uint64_t addressSize)
    : isNoted(addressSize < 8), stackStart(isNoted ? 0x1000'0000 : 0x7EC7'0000'0000'0000),
      handleStart(stackStart + (isNoted ? largestStack : uint64_t{1} << 40)),
      heapStart(handleStart + (isNoted ? uint64_t{1} << 26 : uint64_t{1} << 40)),
      end(isNoted ? 0xF000'0000 : stackStart + (uint64_t{1} << 48)), nextObject(heapStart)
{
}

// ----------------------------------------------------------- where addresses are

void Memory::note(const uint8_t* place, uint64_t number)
{
    if (isNoted && isAddress(number))
    {
        notes.insert(place);
    }
}

void Memory::forget(const uint8_t* start, uint64_t size)
{
    if (isNoted && !notes.empty())
    {
        // One that starts a little earlier is gone too.
        notes.erase(notes.lower_bound(start - 3), notes.lower_bound(start + size));
    }
}

std::vector<uint64_t> Memory::notesIn(const uint8_t* start, uint64_t size) const
{
    std::vector<uint64_t> found;
    if (isNoted && size >= 4)
    {
        for (auto next = notes.lower_bound(start); next != notes.end() && *next <= start + size - 4; ++next)
        {
            found.push_back(static_cast<uint64_t>(*next - start));
        }
    }
    return found;
}

void Memory::copy(uint8_t* to, const uint8_t* from, uint64_t size)
{
    const std::vector<uint64_t> found = notesIn(from, size);
    forget(to, size);
    std::memmove(to, from, size);
    for (const uint64_t offset : found)
    {
        notes.insert(to + offset);
    }
}

// ----------------------------------------------------------------------- memory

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
    forget(made.bytes.get(), size);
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

bool Memory::reserve(Address stackEnd)
{
    const uint64_t size = stackEnd - stackStart;
    if (size > largestStack)
    {
        return false;
    }
    if (size > stack.size())
    {
        const std::vector<uint64_t> found = notesIn(stack.data(), stack.size());
        stack.resize(std::max<uint64_t>(size, std::max<uint64_t>(stack.size() * 2, 4096)));
        forget(stack.data(), stack.size());
        for (const uint64_t offset : found)
        {
            notes.insert(stack.data() + offset);
        }
    }
    return true;
}

} // namespace tempra
