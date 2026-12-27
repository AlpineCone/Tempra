#include "shapes.h"

#include <print>
#include <vector>

int main()
{
    Circle circle(2);
    std::vector<int> numbers = {1, 2, 3};
    std::println("{} {}", circle.area(), numbers.size());
    return 0;
}
