#include <charconv>
#include <cstdint>
#include <cstdio>
#include <format>
#include <iterator>
#include <string>
#include <string_view>

#pragma STDC FP_CONTRACT OFF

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
    std::string text;
    for (int i = 0; i < 2000000; ++i)
    {
        uint32_t number = nextNumber(state);
        std::format_to(std::back_inserter(text), "{};{};{:.2f}\n", i, number, static_cast<double>(number % 100000) / 100);
    }
    uint64_t whole = 0;
    double real = 0;
    std::string_view rest = text;
    while (!rest.empty())
    {
        size_t end = rest.find('\n');
        std::string_view line = rest.substr(0, end);
        rest = rest.substr(end + 1);
        size_t first = line.find(';');
        size_t second = line.find(';', first + 1);
        uint64_t number = 0;
        std::from_chars(line.data() + first + 1, line.data() + second, number);
        double fraction = 0;
        std::from_chars(line.data() + second + 1, line.data() + line.size(), fraction);
        whole += number;
        real += fraction;
    }
    std::printf("%zu %llu %.2f\n", text.size(), static_cast<unsigned long long>(whole), real);
}
