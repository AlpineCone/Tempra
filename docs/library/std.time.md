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

    val birthday = time.DateTime.parse("24.12.1995", "dd.MM.yyyy") catch (_) return;
    console.printLine(birthday.toText("dddd, MMMM d, yyyy"));
}
```
```text
true
1969-07-20 20:17:00 was a Sunday.
Sunday, December 24, 1995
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
| [`DateError`](#dateerror) | Why a text is no date. |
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

- `static DateError!Time parse(str text)`

  Reads a moment as other programs write it, with the difference to UTC or a `Z` for
  none: "2026-12-22T23:33:21Z" or "2026-12-22 23:33:21.5+01:00".

- `string toText()`

  The moment in UTC as other programs read it, such as "2026-12-22T23:33:21Z".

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

- `bool exists()`

  Whether the calendar has this day and the clock this time.

- `Weekday weekday()`

  Which day of the week it is.

- `Order operator <=>(DateTime other)`

  The earlier one comes first.

- `static DateError!DateTime parse(str text)`

  Reads a date such as "2026-12-22", also with a time such as "2026-12-22 23:33" or
  "2026-12-22T23:33:21.5". [`Time.parse`](#time) reads those with a difference to UTC.

- `static DateError!DateTime parse(str text, str pattern)`

  Reads a date that looks like the pattern. What the pattern does not have is the
  start of the year 1970, or 0 for the time. A `d`, `M`, `H`, `h`, `m` or `s` alone
  reads one or two digits. The names are those in English.

      val date = time.DateTime.parse("24.12.2026 18:30", "dd.MM.yyyy HH:mm") catch (_) return;

- `string toText(str pattern)`

  The date in any form. The letters of the pattern stand for these parts:

  | Letters | Part |
  |---|---|
  | `yyyy`, `yy` | The year, such as 2026 or 26 |
  | `M`, `MM`, `MMM`, `MMMM` | The month: 3, 03, Mar or March |
  | `d`, `dd`, `ddd`, `dddd` | The day: 5, 05, Thu or Thursday |
  | `H`, `HH` | The hour from 0 to 23 |
  | `h`, `hh`, `tt` | The hour from 1 to 12, and AM or PM |
  | `m`, `mm`, `s`, `ss` | The minute and the second |
  | `f` to `fffffffff` | As many digits after the seconds |
  | `'at'` | Letters that stand for themselves |

  Everything else, and every other letter, stays as it is.

      val text = time.now().toLocal().toText("ddd, d MMM yyyy 'at' HH:mm");

- `void format(*var TextWriter writer, FormatOptions options)`

  Writes the date and the time of day, with digits of the second for a precision.

### DateError

```tempra declaration
enum DateError : Formattable
{
    Unexpected(usize position), // There should be something else at this place.
    NoSuchDate,                 // There is no such day or time, as with February 30.
}
```

Why a text is no date.

- `void format(*var TextWriter writer, FormatOptions options)`

  Writes a short sentence for people, without a point.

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
