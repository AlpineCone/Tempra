#include <cstdint>
#include <cstdio>
#include <vector>

struct Field
{
    size_t width, height;
    std::vector<uint8_t> cells;

    uint8_t at(size_t x, size_t y) const { return cells[y * width + x]; }

    void step(Field& next) const;
};

void Field::step(Field& next) const
{
    for (size_t y = 1; y < height - 1; ++y)
    {
        for (size_t x = 1; x < width - 1; ++x)
        {
            uint8_t neighbours = at(x - 1, y - 1) + at(x, y - 1) + at(x + 1, y - 1) + at(x - 1, y) + at(x + 1, y) + at(x - 1, y + 1) + at(x, y + 1) + at(x + 1, y + 1);
            next.cells[y * width + x] = neighbours == 3 || (neighbours == 2 && at(x, y) == 1);
        }
    }
}

int main()
{
    size_t size = 1024;
    Field first{ size, size, std::vector<uint8_t>(size * size) };
    Field second = first;
    uint32_t state = 2463534242;
    for (size_t y = 1; y < size - 1; ++y)
    {
        for (size_t x = 1; x < size - 1; ++x)
        {
            state = state * 1664525 + 1013904223;
            first.cells[y * size + x] = static_cast<uint8_t>(state >> 31);
        }
    }
    for (int i = 0; i < 200; ++i)
    {
        first.step(second);
        second.step(first);
    }
    int64_t sum = 0;
    for (uint8_t cell : first.cells)
    {
        sum += cell;
    }
    std::printf("%lld\n", static_cast<long long>(sum));
}
