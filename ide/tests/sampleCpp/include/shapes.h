#pragma once

#include <string>

/// Something with a size.
class Shape
{
public:
    virtual ~Shape() = default;
    virtual double area() const = 0;
    std::string name;
};

class Circle : public Shape
{
public:
    explicit Circle(double radius);
    /// How large it is.
    double area() const override;

private:
    double radius;
};
