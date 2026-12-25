#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

static uint32_t nextNumber(uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

struct Entry
{
    std::string word;
    int count;
};

struct Hash
{
    using is_transparent = void;
    size_t operator()(std::string_view text) const { return std::hash<std::string_view>()(text); }
};

static std::string makeText()
{
    uint32_t state = 2463534242;
    std::string text;
    for (int i = 0; i < 3000000; ++i)
    {
        uint32_t length = 1 + nextNumber(state) % 4;
        for (uint32_t j = 0; j < length; ++j)
        {
            text.push_back(static_cast<char>(97 + nextNumber(state) % 20));
        }
        text += nextNumber(state) % 8 == 0 ? "\n" : " ";
    }
    return text;
}

int main()
{
    std::string text = makeText();
    std::unordered_map<std::string, int, Hash, std::equal_to<>> counts;
    std::string_view rest = text;
    while (!rest.empty())
    {
        size_t end = rest.find('\n');
        std::string_view line = rest.substr(0, end);
        rest = end == rest.npos ? std::string_view() : rest.substr(end + 1);
        while (true)
        {
            size_t space = line.find(' ');
            std::string_view word = line.substr(0, space);
            auto found = counts.find(word);
            if (found != counts.end())
            {
                ++found->second;
            }
            else
            {
                counts.emplace(word, 1);
            }
            if (space == line.npos)
            {
                break;
            }
            line = line.substr(space + 1);
        }
    }
    std::vector<Entry> entries;
    for (const auto& [word, count] : counts)
    {
        entries.push_back({ word, count });
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& left, const Entry& right)
    {
        return left.count > right.count || (left.count == right.count && left.word < right.word);
    });
    for (size_t i = 0; i < 5; ++i)
    {
        std::printf("%s %d\n", entries[i].word.c_str(), entries[i].count);
    }
    std::printf("%zu\n", entries.size());
}
