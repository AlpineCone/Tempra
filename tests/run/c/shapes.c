#include "shapes.h"

#include <stdlib.h>
#include <string.h>

struct Handle
{
    char name[16];
};

int shapes_counter = 3;
const Point shapes_origin = {0.5f, -0.5f};

int *shapes_place(void)
{
    return &shapes_counter;
}

Point point_add(Point a, Point b)
{
    Point result = {a.x + b.x, a.y + b.y};
    return result;
}

Color color_mix(Color a, Color b)
{
    Color result = {(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2, (a.w + b.w) / 2};
    return result;
}

struct Mixed mixed_make(double weight, int32_t count)
{
    struct Mixed result = {weight, count};
    return result;
}

double mixed_total(struct Mixed a, int32_t extra, struct Mixed b)
{
    return a.weight * a.count + extra + b.weight * b.count;
}

Large large_make(int64_t start)
{
    Large result;
    for (int i = 0; i < 5; ++i)
    {
        result.values[i] = start + i;
    }
    return result;
}

int64_t large_sum(Large large)
{
    int64_t sum = 0;
    for (int i = 0; i < 5; ++i)
    {
        sum += large.values[i];
        large.values[i] = 0; // Only the copy changes.
    }
    return sum;
}

Small small_turn(Small small)
{
    Small result = {{small.bytes[2], small.bytes[1], small.bytes[0]}};
    return result;
}

Bits bits_make(unsigned kind, unsigned size, int offset)
{
    Bits result = {kind, size, offset};
    return result;
}

Either either_make(float real)
{
    Either result;
    result.real = real;
    return result;
}

Point point_apply(Point start, Change change, void *data, int times)
{
    for (int i = 0; i < times; ++i)
    {
        start = change(start, data);
    }
    return start;
}

static Point move(Point point, void *data)
{
    (void)data;
    point.x += 1;
    return point;
}

Change point_mover(void)
{
    return move;
}

int64_t sum_all(int count, ...)
{
    va_list list;
    va_start(list, count);
    int64_t sum = 0;
    for (int i = 0; i < count; ++i)
    {
        struct Mixed next = va_arg(list, struct Mixed);
        sum += next.count;
    }
    va_end(list);
    return sum;
}

Handle *handle_open(const char *name)
{
    if (strlen(name) > 15)
    {
        return NULL;
    }
    Handle *result = malloc(sizeof(Handle));
    memcpy(result->name, name, strlen(name) + 1);
    return result;
}

const char *handle_name(const Handle *handle)
{
    return handle->name;
}

void handle_visit(Handle *handle, void (*visit)(Handle *handle, void *data), void *data)
{
    visit(handle, data);
}

void handle_close(Handle *handle)
{
    free(handle);
}

int side_sign(enum Side side)
{
    return side == SIDE_LEFT ? -1 : 1;
}

size_t text_length(const char *text)
{
    return strlen(text);
}

void text_size(const char *text, size_t *size)
{
    *size = strlen(text);
}

void event_fill(Event *event, int64_t code)
{
    event->kind = 2;
    event->code = code;
}

void fill(int32_t *numbers, size_t count, int32_t value)
{
    for (size_t i = 0; i < count; ++i)
    {
        numbers[i] = value;
    }
}
