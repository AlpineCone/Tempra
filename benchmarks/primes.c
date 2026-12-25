#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    size_t limit = 50000000;
    bool* isCrossed = calloc(limit + 1, sizeof(bool));
    int count = 0;
    for (size_t number = 2; number <= limit; ++number)
    {
        if (!isCrossed[number])
        {
            ++count;
            for (size_t multiple = number * number; multiple <= limit; multiple += number)
            {
                isCrossed[multiple] = true;
            }
        }
    }
    printf("%d\n", count);
    free(isCrossed);
    return 0;
}
