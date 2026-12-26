// What headers.tempra imports.
#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHAPES_VERSION 7
#define SHAPES_LIMIT (1u << 20)
#define SHAPES_NAME "shapes"
#define SHAPES_RATIO 0.25f
#define SHAPES_OTHER SHAPES_VERSION
#define SHAPES_ORIGIN shapes_origin
#define SHAPES_PLACE (*shapes_place())
#define SHAPES_DOUBLED (shapes_counter * 2)
#define SHAPES_SQUARE(x) ((x) * (x))

typedef struct
{
    float x, y;
} Point;

typedef struct
{
    float x, y, z, w;
} Color;

struct Mixed
{
    double weight;
    int32_t count;
};

typedef struct
{
    int64_t values[5];
} Large;

typedef struct
{
    uint8_t bytes[3];
} Small;

typedef struct
{
    unsigned kind : 3;
    unsigned size : 10;
    int offset : 6;
} Bits;

typedef union
{
    int32_t number;
    float real;
} Either;

typedef struct
{
    int kind;
    union
    {
        Point point;
        int64_t code;
    };
} Event;

enum Side
{
    SIDE_LEFT,
    SIDE_RIGHT = 5
};

typedef struct Handle Handle;

typedef Point (*Change)(Point point, void *data);

extern int shapes_counter;
extern const Point shapes_origin;
int *shapes_place(void);

Point point_add(Point a, Point b);
Color color_mix(Color a, Color b);
struct Mixed mixed_make(double weight, int32_t count);
double mixed_total(struct Mixed a, int32_t extra, struct Mixed b);
Large large_make(int64_t start);
int64_t large_sum(Large large);
Small small_turn(Small small);
Bits bits_make(unsigned kind, unsigned size, int offset);
Either either_make(float real);
Point point_apply(Point start, Change change, void *data, int times);
Change point_mover(void);
int64_t sum_all(int count, ...);
Handle *handle_open(const char *name);
const char *handle_name(const Handle *handle);
void handle_visit(Handle *handle, void (*visit)(Handle *handle, void *data), void *data);
void handle_close(Handle *handle);
int side_sign(enum Side side);
size_t text_length(const char *text);
void text_size(const char *text, size_t *size);
void event_fill(Event *event, int64_t code);
void fill(int32_t *numbers, size_t count, int32_t value);

static inline int32_t twice(int32_t value)
{
    return 2 * value;
}

static inline Point point_scaled(Point point, float by)
{
    Point result = {point.x * by, point.y * by};
    return result;
}

#ifdef __cplusplus
}
#endif
