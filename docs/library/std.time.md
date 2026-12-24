# std.time

The clock, waiting, and dates.

```tempra
import std.console;
import std.time;

void main()
{
    val watch = time.Stopwatch();
    time.sleep(time.milliseconds(20));
    console.printLine("{watch.elapsed() >= time.milliseconds(20)}");

    val landing = time.DateTime { year = 1969, month = 7, day = 20, hour = 20, minute = 17 };
    console.printLine("{landing} was a {landing.weekday()}.");
}
```
```text
true
1969-07-20 20:17:00 was a Sunday.
```

| Name | What it is |
|---|---|
| [`Duration`](#duration) | How long something takes, up to 292 years. |
| [`nanoseconds`](#nanoseconds) | A thousand of these are a microsecond. |
| [`microseconds`](#microseconds) | A thousand of these are a millisecond. |
| [`milliseconds`](#milliseconds) | A thousand of these are a second. |
| [`seconds`](#seconds) | As in `time.seconds(5)`. |
| [`minutes`](#minutes) | Each has 60 seconds. |
| [`hours`](#hours) | Each has 60 minutes. |
| [`days`](#days) | Each has 24 hours, also when the clocks change. |
| [`sleep`](#sleep) | Lets this thread wait for at least this long. |
| [`Stopwatch`](#stopwatch) | Measures how much time goes by, whatever happens to the clock. |
| [`Time`](#time) | A moment, from the year 1677 to 2262. |
| [`now`](#now) | What the clock of the computer shows. |
| [`DateTime`](#datetime) | A date and a time of day. |
| [`Weekday`](#weekday) | A day of the week. |
| [`differenceToUtc`](#differencetoutc) | How much later clocks show it here than in UTC. |

## Durations

### Duration

```tempra declaration
struct Duration : Ordered, Formattable
```

How long something takes, up to 292 years. In a text it looks like "1.5 s" or "20 ms".

    time.sleep(time.milliseconds(20));

- `int64 nanoseconds`

  The whole duration as one number.

- `float64 inSeconds()`

  The same with a fraction, such as 1.5.

- `float64 inMilliseconds()`

  The same with a fraction, such as 1500.0.

- `Duration operator +(Duration other)`

  Both together.

- `Duration operator -(Duration other)`

  What is left. It can be below zero.

- `Duration operator *(int64 factor)`

  Several times as long.

- `Duration operator /(int64 divisor)`

  Split into equal parts.

- `Order operator <=>(Duration other)`

  The shorter one comes first.

- `void format(*var TextWriter writer, FormatOptions options)`

  Chooses the unit that fits. A precision such as `{duration:.1}` limits the digits.

### nanoseconds

```tempra declaration
Duration nanoseconds(int64 count)
```

A thousand of these are a microsecond.

### microseconds

```tempra declaration
Duration microseconds(int64 count)
```

A thousand of these are a millisecond.

### milliseconds

```tempra declaration
Duration milliseconds(int64 count)
```

A thousand of these are a second.

### seconds

```tempra declaration
Duration seconds(int64 count)
```

As in `time.seconds(5)`.

### minutes

```tempra declaration
Duration minutes(int64 count)
```

Each has 60 seconds.

### hours

```tempra declaration
Duration hours(int64 count)
```

Each has 60 minutes.

### days

```tempra declaration
Duration days(int64 count)
```

Each has 24 hours, also when the clocks change.

### sleep

```tempra declaration
void sleep(Duration duration)
```

Lets this thread wait for at least this long.

### Stopwatch

```tempra declaration
struct Stopwatch
```

Measures how much time goes by, whatever happens to the clock.

    val watch = time.Stopwatch();
    work();
    console.printLine("It took {watch.elapsed()}.");

- `this()`

  Starts now.

- `Duration elapsed()`

  The time since this was made, or since the last `restart`.

- `Duration restart() var`

  Starts from zero again. Returns the time until now.

## Times

### Time

```tempra declaration
struct Time : Ordered
```

A moment, from the year 1677 to 2262. The difference of two is a [`Duration`](#duration).

- `int64 nanoseconds`

  Since the start of 1970 in UTC, without leap seconds.

- `Duration operator -(Time other)`

  How long it is from the other moment to this one.

- `Time operator +(Duration duration)`

  The moment that is so much later.

- `Order operator <=>(Time other)`

  The earlier one comes first.

- `DateTime toUtc()`

  The date in UTC.

- `DateTime toLocal()`

  The date where the user of this computer is.

### now

```tempra declaration
Time now()
```

What the clock of the computer shows. Somebody may set it, so this can jump. A
[`Stopwatch`](#stopwatch) measures how long something takes.

## Dates

### DateTime

```tempra declaration
struct DateTime : Ordered, Formattable
```

A date and a time of day. In a text it looks like "2026-12-22 23:33:21", and with a
precision such as `{date:.3}` there are that many digits after the seconds.

    val date = time.now().toLocal();
    console.printLine("{date.year}, on a {date.weekday()}");

- `int32 year`

  As in 2026.

- `int32 month`

  From 1 to 12.

- `int32 day`

  From 1 to 31.

- `int32 hour = 0`

  From 0 to 23.

- `int32 minute = 0`

  From 0 to 59.

- `int32 second = 0`

  From 0 to 59.

- `int32 nanosecond = 0`

  The part of a second that is over.

- `Time utcTime()`

  The moment, if this is a date in UTC. Values outside of their range count on, so day
  32 of January is February 1.

- `Time localTime()`

  The moment, if this is a date where the user of this computer is.

- `Weekday weekday()`

  Which day of the week it is.

- `Order operator <=>(DateTime other)`

  The earlier one comes first.

- `void format(*var TextWriter writer, FormatOptions options)`

  Writes the date and the time of day, with digits of the second for a precision.

### Weekday

```tempra declaration
enum Weekday
{
    Monday,
    Tuesday,
    Wednesday,
    Thursday,
    Friday,
    Saturday,
    Sunday,
}
```

A day of the week.

### differenceToUtc

```tempra declaration
Duration differenceToUtc(Time time)
```

How much later clocks show it here than in UTC. That depends on the time, because of
summer time. It is 0 if the system does not know.
