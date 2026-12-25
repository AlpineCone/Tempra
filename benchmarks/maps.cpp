#include <cstdint>
#include <cstdio>
#include <unordered_map>

static uint32_t nextNumber(uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

int main()
{
    uint32_t state = 2463534242;
    std::unordered_map<uint32_t, uint32_t> counts;
    for (int i = 0; i < 4000000; ++i)
    {
        counts[nextNumber(state) % 1000000] += 1;
    }
    uint64_t found = 0;
    for (uint32_t i = 0; i < 4000000; ++i)
    {
        if (counts.find(i * 7 % 2000003) != counts.end())
        {
            ++found;
        }
    }
    for (uint32_t i = 0; i < 500000; ++i)
    {
        counts.erase(i * 2);
    }
    uint64_t sum = 0;
    for (const auto& [key, count] : counts)
    {
        sum += static_cast<uint64_t>(key) * count;
    }
    std::printf("%zu %llu %llu\n", counts.size(), static_cast<unsigned long long>(found), static_cast<unsigned long long>(sum));
}
