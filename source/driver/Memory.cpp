// The compiler makes millions of small objects, and the allocators of most systems are slow with
// them. So `new` gets its memory from the allocator that programs in Tempra have. Only what asks
// for a larger alignment than usual still comes from the system, and so does `malloc`.

#include <cstddef>
#include <new>

extern "C" void* tempraAllocate(std::size_t size);
extern "C" void tempraFree(void* block);

void* operator new(std::size_t size)
{
    while (true)
    {
        if (void* const block = tempraAllocate(size))
        {
            return block;
        }
        const std::new_handler handler = std::get_new_handler();
        if (handler == nullptr)
        {
            throw std::bad_alloc();
        }
        handler();
    }
}

// The other forms call these.
void operator delete(void* block) noexcept
{
    tempraFree(block);
}

void operator delete(void* block, std::size_t) noexcept
{
    tempraFree(block);
}
