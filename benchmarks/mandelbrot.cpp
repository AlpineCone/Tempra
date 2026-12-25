#include <atomic>
#include <cstdint>
#include <cstdio>
#include <numeric>
#include <thread>
#include <vector>

#pragma STDC FP_CONTRACT OFF

static int stepsAt(double x, double y)
{
    double real = 0, imaginary = 0;
    int steps = 0;
    while (steps < 500 && real * real + imaginary * imaginary <= 4.0)
    {
        double next = real * real - imaginary * imaginary + x;
        imaginary = 2.0 * real * imaginary + y;
        real = next;
        ++steps;
    }
    return steps;
}

int main()
{
    size_t size = 1200;
    std::vector<int64_t> rows(size);
    std::atomic<size_t> nextRow = 0;
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < std::thread::hardware_concurrency(); ++i)
    {
        threads.emplace_back([&]
        {
            for (size_t row = nextRow++; row < size; row = nextRow++)
            {
                double y = static_cast<double>(row) * 2.0 / static_cast<double>(size) - 1.0;
                int64_t sum = 0;
                for (size_t column = 0; column < size; ++column)
                {
                    sum += stepsAt(static_cast<double>(column) * 3.0 / static_cast<double>(size) - 2.0, y);
                }
                rows[row] = sum;
            }
        });
    }
    for (std::thread& each : threads)
    {
        each.join();
    }
    std::printf("%lld\n", static_cast<long long>(std::accumulate(rows.begin(), rows.end(), int64_t(0))));
}
