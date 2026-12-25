#include <cmath>
#include <cstdio>
#include <vector>

#pragma STDC FP_CONTRACT OFF

static double entry(size_t row, size_t column)
{
    size_t sum = row + column;
    return 1.0 / static_cast<double>(sum * (sum + 1) / 2 + row + 1);
}

static void multiply(const std::vector<double>& input, std::vector<double>& output, bool isTurned)
{
    for (size_t row = 0; row < output.size(); ++row)
    {
        double sum = 0;
        for (size_t column = 0; column < input.size(); ++column)
        {
            sum += input[column] * (isTurned ? entry(column, row) : entry(row, column));
        }
        output[row] = sum;
    }
}

int main()
{
    size_t size = 1500;
    std::vector<double> u(size, 1), v(size), between(size);
    for (int i = 0; i < 10; ++i)
    {
        multiply(u, between, false);
        multiply(between, v, true);
        multiply(v, between, false);
        multiply(between, u, true);
    }
    double uv = 0, vv = 0;
    for (size_t i = 0; i < size; ++i)
    {
        uv += u[i] * v[i];
        vv += v[i] * v[i];
    }
    std::printf("%.9f\n", std::sqrt(uv / vv));
}
