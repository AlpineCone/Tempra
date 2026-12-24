# core.numbers

Functions for numbers that need no import. More are in [`std.math`](std.math.md).

```tempra
import std.console;

void main()
{
    int32 number = 300;
    console.printLine("{min(3, 5)} {number.clamp(0, 255)} {(-4).abs()} {maxValue<uint8>()}");
    val small = number.tryCast<uint8>();
    if (small == null)
    {
        console.printLine("{number} does not fit into a uint8.");
    }
}
```
```text
3 255 4 255
300 does not fit into a uint8.
```

| Name | What it is |
|---|---|
| [`min`](#min) | The smaller one of two values. |
| [`max`](#max) | The larger one of two values. |
| [`clamp`](#clamp) | The value, or the limit that it is beyond. |
| [`abs`](#abs) | The value without its sign. |
| [`maxValue`](#maxvalue) | The largest number that the type holds. |
| [`minValue`](#minvalue) | The smallest number that the type holds. |
| [`isSigned`](#issigned) | Whether the type has negative numbers. |
| [`tryCast`](#trycast) | The number as another type, or null if it does not fit there. |
| [`tryAdd`](#tryadd) | The sum, or null if it does not fit. |
| [`trySubtract`](#trysubtract) | The difference, or null if it does not fit. |
| [`tryMultiply`](#trymultiply) | The product, or null if it does not fit. |

## Numbers

### min

```tempra declaration
T min<T : Ordered + Copyable>(T first, T second)
```

The smaller one of two values.

### max

```tempra declaration
T max<T : Ordered + Copyable>(T first, T second)
```

The larger one of two values.

### clamp

```tempra declaration
T clamp<T : Ordered + Copyable>(this T value, T lowest, T highest)
```

The value, or the limit that it is beyond.

### abs

```tempra declaration
N abs<N : Number>(this N value)
```

The value without its sign.

### maxValue

```tempra declaration
I maxValue<I : Integer>()
```

The largest number that the type holds.

### minValue

```tempra declaration
I minValue<I : Integer>()
```

The smallest number that the type holds.

### isSigned

```tempra declaration
bool isSigned<I : Integer>()
```

Whether the type has negative numbers.

### tryCast

```tempra declaration
?To tryCast<To : Integer, From : Integer>(this From value)
```

The number as another type, or null if it does not fit there.

### tryAdd

```tempra declaration
?I tryAdd<I : Integer>(this I first, I second)
```

The sum, or null if it does not fit.

### trySubtract

```tempra declaration
?I trySubtract<I : Integer>(this I first, I second)
```

The difference, or null if it does not fit.

### tryMultiply

```tempra declaration
?I tryMultiply<I : Integer>(this I first, I second)
```

The product, or null if it does not fit.
