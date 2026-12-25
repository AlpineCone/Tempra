#include <algorithm>
#include <cstdio>
#include <vector>

int main()
{
    size_t size = 10;
    std::vector<int> order(size), work(size);
    std::vector<size_t> count(size);
    for (size_t i = 0; i < size; ++i)
    {
        order[i] = static_cast<int>(i);
    }
    int most = 0, checksum = 0, round = 0;
    size_t r = size;
    while (true)
    {
        while (r != 1)
        {
            count[r - 1] = r;
            --r;
        }
        for (size_t i = 0; i < size; ++i)
        {
            work[i] = order[i];
        }
        int turns = 0;
        size_t first = static_cast<size_t>(work[0]);
        while (first != 0)
        {
            size_t low = 0, high = first;
            while (low < high)
            {
                int kept = work[low];
                work[low] = work[high];
                work[high] = kept;
                ++low;
                --high;
            }
            ++turns;
            first = static_cast<size_t>(work[0]);
        }
        most = std::max(most, turns);
        checksum += round % 2 == 0 ? turns : -turns;
        while (true)
        {
            if (r == size)
            {
                std::printf("%d %d\n", checksum, most);
                return 0;
            }
            int kept = order[0];
            for (size_t i = 0; i < r; ++i)
            {
                order[i] = order[i + 1];
            }
            order[r] = kept;
            if (--count[r] > 0)
            {
                break;
            }
            ++r;
        }
        ++round;
    }
}
