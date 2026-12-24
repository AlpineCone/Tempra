# std.atomics

Single values that several threads can use and change at the same time.

```tempra
import std.atomics;
import std.console;
import std.threads;

atomics.Atomic<int32> visitors = atomics.Atomic<int32>(0);

void main()
{
    threads.forEachIndex(100, (index) => { visitors.add(1); });
    console.printLine("{visitors.load()} visitors");
}
```
```text
100 visitors
```

Several values that belong together need [`threads.Locked`](std.threads.md#locked) instead.

| Name | What it is |
|---|---|
| [`Atomic`](#atomic) | A value that threads read and change without a lock. |
| [`add`](#add) | Adds to an integer, and wraps around where the sum does not fit. |
| [`addUnordered`](#addunordered) | The same, but without an order. |
| [`subtract`](#subtract) | Subtracts from an integer in the same way. |

### Atomic

```tempra declaration
struct Atomic<T : Copyable + Equatable> : unsafe ThreadSafe
```

A value that threads read and change without a lock. It can be an integer, a `bool`, a
character, a pointer, or an enum without data.

All threads see the changes to all such values in one order. The functions with
`Unordered` in their name are faster and promise that only for each value on its own,
which is enough for counting. After `loadAcquired` gave what another thread stored with
`storeReleased`, everything that thread wrote before can be seen as well.

    Atomic<int32> visitors = Atomic<int32>(0);
    visitors.add(1);

- `this(T value)`

  A value to start with.

- `T load()`

  The value that is there now.

- `T loadUnordered()`

  The same without an order, which is enough for a counter.

- `T loadAcquired()`

  The same, and what the thread that stored the value wrote before can be seen as well.

- `void store(T newValue)`

  Puts another value there.

- `void storeUnordered(T newValue)`

  The same without an order.

- `void storeReleased(T newValue)`

  The same, and lets a thread that reads it with `loadAcquired` see everything from before.

- `T exchange(T newValue)`

  Stores a value, and returns the one that was there.

- `?T exchangeIfEqual(T expected, T newValue)`

  Stores a value only if the expected one is there. Returns null if that worked, and
  otherwise what was there instead.

### add

```tempra declaration
I add<I : Integer>(this Atomic<I> number, I summand)
```

Adds to an integer, and wraps around where the sum does not fit. Returns the value from
before.

### addUnordered

```tempra declaration
I addUnordered<I : Integer>(this Atomic<I> number, I summand)
```

The same, but without an order. See [`Atomic`](#atomic).

### subtract

```tempra declaration
I subtract<I : Integer>(this Atomic<I> number, I subtrahend)
```

Subtracts from an integer in the same way.
