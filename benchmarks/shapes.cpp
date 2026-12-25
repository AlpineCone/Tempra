#include <cstdio>
#include <memory>
#include <vector>

#pragma STDC FP_CONTRACT OFF

class Shape
{
public:
    virtual ~Shape() = default;
    virtual double area() const = 0;
    virtual void grow(double factor) = 0;
};

class Circle final : public Shape
{
public:
    explicit Circle(double radius) : radius(radius) {}
    double area() const override { return radius * radius * 3.14159265358979; }
    void grow(double factor) override { radius *= factor; }

private:
    double radius;
};

class Rectangle final : public Shape
{
public:
    Rectangle(double width, double height) : width(width), height(height) {}
    double area() const override { return width * height; }
    void grow(double factor) override
    {
        width *= factor;
        height *= factor;
    }

private:
    double width, height;
};

int main()
{
    std::vector<std::unique_ptr<Shape>> shapes;
    for (int i = 0; i < 10000; ++i)
    {
        double size = (i % 100) * 0.01 + 1;
        if (i % 3 == 0)
        {
            shapes.push_back(std::make_unique<Circle>(size));
        }
        else
        {
            shapes.push_back(std::make_unique<Rectangle>(size, size * 2));
        }
    }
    double sum = 0;
    for (int round = 0; round < 5000; ++round)
    {
        for (auto& shape : shapes)
        {
            shape->grow(round % 2 == 0 ? 1.25 : 0.8);
            sum += shape->area();
        }
    }
    std::printf("%.0f\n", sum);
}
