# std.math

Calculations with numbers, beyond the operators.

```tempra
import std.console;
import std.math;

void main()
{
    val angle = (30.0).radians();
    console.printLine("{angle.sin():.3} {(2.0).sqrt():.4} {(2.5).round()}");
    console.printLine("{(3).power(4)} {math.greatestCommonDivisor(12, 18)} {math.divideDown(-7, 2)}");
}
```
```text
0.500 1.4142 3.0
81 6 -4
```

Most of these are called on a number, as if they were its methods. They work for every type
with a fraction, and give the same type. Types with more than 64 bits are calculated with the
precision of a `float128`, apart from the last digits. Only angles beyond 10^40 have less.

| Name | What it is |
|---|---|
| [`pi`](#pi) | How many times longer the way around a circle is than the way across. |
| [`e`](#e) | The base of the natural logarithm. |
| [`infinity`](#infinity) | Larger than every other number. |
| [`notANumber`](#notanumber) | The result of a calculation that has none, such as 0.0 / 0.0. |
| [`isNotANumber`](#isnotanumber) | Whether the value is not equal to itself, as only `notANumber` is. |
| [`isFinite`](#isfinite) | Whether this is a number, and not infinite. |
| [`sqrt`](#sqrt) | The square root. |
| [`cbrt`](#cbrt) | The cube root. |
| [`exp`](#exp) | `e` to the power of the value. |
| [`log`](#log) | The natural logarithm. |
| [`log2`](#log2) | The logarithm to base 2. |
| [`log10`](#log10) | The logarithm to base 10. |
| [`sin`](#sin) | Of an angle in radians. |
| [`cos`](#cos) | Of an angle in radians. |
| [`tan`](#tan) | Of an angle in radians. |
| [`asin`](#asin) | The angle whose sine this is. |
| [`acos`](#acos) | The angle whose cosine this is. |
| [`atan`](#atan) | The angle whose tangent this is. |
| [`sinh`](#sinh) | The hyperbolic sine. |
| [`cosh`](#cosh) | The hyperbolic cosine. |
| [`tanh`](#tanh) | The hyperbolic tangent. |
| [`floor`](#floor) | The whole number below, or the value itself. |
| [`ceil`](#ceil) | The whole number above, or the value itself. |
| [`trunc`](#trunc) | The whole number next to it, in the direction of zero. |
| [`round`](#round) | The nearest whole number. |
| [`pow`](#pow) | `x` to the power of `exponent`. |
| [`atan2`](#atan2) | The angle from the positive x axis to the point (x, y), from -pi to pi. |
| [`hypot`](#hypot) | How far the point (x, y) is from zero, without an overflow on the way. |
| [`mix`](#mix) | The value between `start` and `end`, where 0 is at the start and 1 at the end. |
| [`radians`](#radians) | Turns an angle in degrees into radians. |
| [`degrees`](#degrees) | Turns an angle in radians into degrees. |
| [`divideDown`](#dividedown) | The quotient, rounded down. |
| [`remainderDown`](#remainderdown) | What is left after `divideDown`. |
| [`power`](#power) | `x` multiplied with itself this often. |
| [`greatestCommonDivisor`](#greatestcommondivisor) | The largest number that divides both. |
| [`countOnes`](#countones) | How many bits of the number are 1. |
| [`leadingZeros`](#leadingzeros) | How many bits are 0 in front of the highest one that is 1. |
| [`trailingZeros`](#trailingzeros) | How many bits are 0 behind the lowest one that is 1. |

### pi

```tempra declaration
float64 pi
```

How many times longer the way around a circle is than the way across.

### e

```tempra declaration
float64 e
```

The base of the natural logarithm.

### infinity

```tempra declaration
float64 infinity
```

Larger than every other number.

### notANumber

```tempra declaration
float64 notANumber
```

The result of a calculation that has none, such as 0.0 / 0.0. It is not even equal to
itself.

### isNotANumber

```tempra declaration
bool isNotANumber<R : Real>(this R value)
```

Whether the value is not equal to itself, as only [`notANumber`](#notanumber) is.

### isFinite

```tempra declaration
bool isFinite<R : Real>(this R value)
```

Whether this is a number, and not infinite.

## With a fraction

### sqrt

```tempra declaration
R sqrt<R : Real>(this R value)
```

The square root.

### cbrt

```tempra declaration
R cbrt<R : Real>(this R value)
```

The cube root.

### exp

```tempra declaration
R exp<R : Real>(this R value)
```

[`e`](#e) to the power of the value.

### log

```tempra declaration
R log<R : Real>(this R value)
```

The natural logarithm.

### log2

```tempra declaration
R log2<R : Real>(this R value)
```

The logarithm to base 2.

### log10

```tempra declaration
R log10<R : Real>(this R value)
```

The logarithm to base 10.

### sin

```tempra declaration
R sin<R : Real>(this R value)
```

Of an angle in radians.

### cos

```tempra declaration
R cos<R : Real>(this R value)
```

Of an angle in radians.

### tan

```tempra declaration
R tan<R : Real>(this R value)
```

Of an angle in radians.

### asin

```tempra declaration
R asin<R : Real>(this R value)
```

The angle whose sine this is.

### acos

```tempra declaration
R acos<R : Real>(this R value)
```

The angle whose cosine this is.

### atan

```tempra declaration
R atan<R : Real>(this R value)
```

The angle whose tangent this is.

### sinh

```tempra declaration
R sinh<R : Real>(this R value)
```

The hyperbolic sine.

### cosh

```tempra declaration
R cosh<R : Real>(this R value)
```

The hyperbolic cosine.

### tanh

```tempra declaration
R tanh<R : Real>(this R value)
```

The hyperbolic tangent.

### floor

```tempra declaration
R floor<R : Real>(this R value)
```

The whole number below, or the value itself.

### ceil

```tempra declaration
R ceil<R : Real>(this R value)
```

The whole number above, or the value itself.

### trunc

```tempra declaration
R trunc<R : Real>(this R value)
```

The whole number next to it, in the direction of zero.

### round

```tempra declaration
R round<R : Real>(this R value)
```

The nearest whole number. A half goes away from zero.

### pow

```tempra declaration
R pow<R : Real>(this R x, R exponent)
```

`x` to the power of `exponent`.

### atan2

```tempra declaration
R atan2<R : Real>(R y, R x)
```

The angle from the positive x axis to the point (x, y), from -pi to pi.

### hypot

```tempra declaration
R hypot<R : Real>(R x, R y)
```

How far the point (x, y) is from zero, without an overflow on the way.

### mix

```tempra declaration
R mix<R : Real>(R start, R end, R share)
```

The value between `start` and `end`, where 0 is at the start and 1 at the end.

### radians

```tempra declaration
R radians<R : Real>(this R degrees)
```

Turns an angle in degrees into radians.

### degrees

```tempra declaration
R degrees<R : Real>(this R radians)
```

Turns an angle in radians into degrees.

## Whole numbers

### divideDown

```tempra declaration
I divideDown<I : Integer>(I dividend, I divisor)
```

The quotient, rounded down. `/` rounds toward zero.

    math.divideDown(-7, 2) == -4

### remainderDown

```tempra declaration
I remainderDown<I : Integer>(I dividend, I divisor)
```

What is left after [`divideDown`](#dividedown). It has the sign of the divisor.

### power

```tempra declaration
I power<I : Integer>(this I x, uint32 exponent)
```

`x` multiplied with itself this often. This is exact, and an overflow like any other if
it does not fit.

### greatestCommonDivisor

```tempra declaration
I greatestCommonDivisor<I : Integer>(I first, I second)
```

The largest number that divides both. It is 0 only if both are.

## Bits

### countOnes

```tempra declaration
uint32 countOnes<I : Integer>(this I value)
```

How many bits of the number are 1.

### leadingZeros

```tempra declaration
uint32 leadingZeros<I : Integer>(this I value)
```

How many bits are 0 in front of the highest one that is 1.

### trailingZeros

```tempra declaration
uint32 trailingZeros<I : Integer>(this I value)
```

How many bits are 0 behind the lowest one that is 1.
