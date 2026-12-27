#include "shapes.h"

Circle::Circle(double radius) : radius(radius)
{
    name = "circle";
}

double Circle::area() const
{
    return 3 * radius * radius * SCALE;
}
