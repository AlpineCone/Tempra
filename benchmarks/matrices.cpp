#include <cstdio>
#include <vector>

#pragma STDC FP_CONTRACT OFF

struct Matrix
{
    size_t rows, columns;
    std::vector<double> cells;

    Matrix(size_t rows, size_t columns) : rows(rows), columns(columns), cells(rows * columns) {}

    double at(size_t row, size_t column) const { return cells[row * columns + column]; }
    void set(size_t row, size_t column, double value) { cells[row * columns + column] = value; }
};

static Matrix multiply(const Matrix& left, const Matrix& right)
{
    Matrix result(left.rows, right.columns);
    for (size_t row = 0; row < left.rows; ++row)
    {
        for (size_t middle = 0; middle < left.columns; ++middle)
        {
            double factor = left.at(row, middle);
            for (size_t column = 0; column < right.columns; ++column)
            {
                result.set(row, column, result.at(row, column) + factor * right.at(middle, column));
            }
        }
    }
    return result;
}

int main()
{
    size_t size = 700;
    Matrix left(size, size), right(size, size);
    for (size_t row = 0; row < size; ++row)
    {
        for (size_t column = 0; column < size; ++column)
        {
            left.set(row, column, static_cast<double>((row * column) % 7) + 0.5);
            right.set(row, column, static_cast<double>((row + column) % 5) - 1.5);
        }
    }
    Matrix product = multiply(left, right);
    double sum = 0;
    for (size_t i = 0; i < size; ++i)
    {
        sum += product.at(i, size - 1 - i);
    }
    std::printf("%.3f\n", sum);
}
