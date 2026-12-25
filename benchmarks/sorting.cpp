#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

struct Player
{
    uint32_t score, level;
    uint64_t id;
};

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
    std::vector<uint32_t> numbers;
    std::vector<Player> players;
    for (int i = 0; i < 3000000; ++i)
    {
        numbers.push_back(nextNumber(state));
        uint32_t score = nextNumber(state) % 10000;
        uint32_t level = nextNumber(state) % 100;
        players.push_back({ score, level, static_cast<uint64_t>(i) });
    }
    std::sort(numbers.begin(), numbers.end());
    std::sort(players.begin(), players.end(), [](const Player& left, const Player& right)
    {
        return left.score > right.score || (left.score == right.score && left.id < right.id);
    });
    uint64_t sum = 0;
    for (size_t i = 0; i < numbers.size(); ++i)
    {
        sum += static_cast<uint64_t>(numbers[i]) * (i % 10);
    }
    for (size_t i = 0; i < players.size(); ++i)
    {
        sum += players[i].id * (i % 10);
    }
    std::printf("%llu\n", static_cast<unsigned long long>(sum));
}
