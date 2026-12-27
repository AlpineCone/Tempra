# std.threads

Doing several things at the same time.

```tempra
import std.console;
import std.threads;

int64 sumOf([]int64 numbers)
{
    return numbers.sum();
}

!void main()
{
    // One thread that computes something while this one goes on.
    List<int64> numbers = [1, 2, 3];
    val task = try threads.compute(own () => sumOf(numbers));
    console.printLine("{task.result()}");

    // Many at once, which add to the same value.
    val total = threads.Locked<int64>(0);
    threads.forEachIndex(1000, (index) =>
    {
        total.use((sum) => { sum += cast<int64>(index); });
    });
    console.printLine("{total.copy()}");
}
```
```text
6
499500
```

The compiler refuses what would let two threads change the same thing at once. What
several threads have to change belongs into a [`Locked`](#locked) or an [`atomics.Atomic`](std.atomics.md#atomic), and a
[`Queue`](#queue) brings values from one thread to another.

| Name | What it is |
|---|---|
| [`Thread`](#thread) | A thread that runs a function. |
| [`start`](#start) | Calls the function on a new thread. |
| [`Task`](#task) | A value that another thread computes. |
| [`compute`](#compute) | Calls the function on a new thread, and lets this one go on until it needs the result. |
| [`processorCount`](#processorcount) | How many threads can run at the same time on this computer. |
| [`forEachIndex`](#foreachindex) | Calls the function for every index from 0 up to the count, on as many threads as there are processors, and returns when all calls are done. |
| [`forEach`](#foreach) | Calls the function for every item in the same way. |
| [`changeEach`](#changeeach) | The same for items that the function changes. |
| [`together`](#together) | Calls both functions at the same time, and returns when both are done. |
| [`Locked`](#locked) | A value that only one thread can use at a time. |
| [`copy`](#copy) | A copy of the value. |
| [`Queue`](#queue) | Brings values from threads to others, in the order in which they come. |

## Threads

### Thread

```tempra declaration
struct Thread
```

A thread that runs a function. When this value ends, it waits until the function has
returned, so no thread is forgotten.

- `void wait() own`

  Waits until the function has returned.

- `void detach() own`

  Lets the thread go on alone. The program does not wait for it when `main` ends.

### start

```tempra declaration
system.SystemError!Thread start(@sendable own void() work)
```

Calls the function on a new thread. It has to own everything that it uses, because the
thread may outlive the function that starts it.

    val thread = try threads.start(own () => save(document));
    ...
    thread.wait();

### Task

```tempra declaration
struct Task<R : Sendable>
```

A value that another thread computes. See [`compute`](#compute).

- `R result() own`

  Waits until the value is there, and returns it.

### compute

```tempra declaration
system.SystemError!Task<R> compute<R : Sendable>(@sendable own R() work)
```

Calls the function on a new thread, and lets this one go on until it needs the result.

    val task = try threads.compute(own () => sumOf(numbers));
    ...
    console.printLine("{task.result()}");

### processorCount

```tempra declaration
usize processorCount()
```

How many threads can run at the same time on this computer.

## Many at once

### forEachIndex

```tempra declaration
void forEachIndex(usize count, @shared void(usize) work)
```

Calls the function for every index from 0 up to the count, on as many threads as there
are processors, and returns when all calls are done. Their order is not known, and none
of them may wait for another one.

In a program, the threads stay for the next time, so this is also good for short work that
comes often. A library starts new ones each time, because it can be unloaded.

    val total = atomics.Atomic<usize>(0);
    threads.forEachIndex(1000, (index) => { total.add(index); });

### forEach

```tempra declaration
void forEach<T : Sendable>([]T items, @shared void(T) work)
```

Calls the function for every item in the same way. It can read what is around it.

    threads.forEach(files, (file) => check(file));

### changeEach

```tempra declaration
void changeEach<T : Sendable>([]var T items, @shared void(var T) work)
```

The same for items that the function changes.

    threads.changeEach(var images, (image) => { image.shrink(); });

### together

```tempra declaration
void together(@sendable void() first, @sendable void() second)
```

Calls both functions at the same time, and returns when both are done. They can use the
variables around them, as long as none of them changes what the other one uses.

    threads.together(() => left.sort(), () => right.sort());

## Locks

### Locked

```tempra declaration
struct Locked<T : Sendable> : unsafe ThreadSafe
```

A value that only one thread can use at a time.

    val total = threads.Locked<int64>(0);
    threads.forEach(orders, (order) => { total.use((sum) => { sum += order.price; }); });
    console.printLine("{total.copy()}");

- `this(own T value)`

  A value to start with.

- `void use(void(var T) work)`

  Calls the function while no other thread can use the value. The function must not
  use the same value again through this, because it would wait for itself.

- `void useWhen(bool(T) condition, void(var T) work)`

  Waits until the condition holds, and calls the function then. The condition is
  looked at again whenever another thread has used the value.

- `R get<R : Owned>(R(var T) work)`

  The same, and returns what the function gives back. That cannot point into the value.

      val largest = prices.get((list) => list.max() ?? 0);

- `R getWhen<R : Owned>(bool(T) condition, R(var T) work)`

  The same as `useWhen`, and returns what the function gives back.

      val next = waiting.getWhen((list) => list.length > 0, (list) => list.removeAt(0));

- `T exchange(own T newValue)`

  Puts another value there, and returns the one that was there.

### copy

```tempra declaration
T copy<T : Sendable + Copyable>(this Locked<T> locked)
```

A copy of the value.

### Queue

```tempra declaration
struct Queue<T : Sendable>
```

Brings values from threads to others, in the order in which they come.

    val jobs = threads.Queue<string>();
    ...
    while (true)
    {
        val job = jobs.take() ?? break;
        ...
    }

- `void add(own T value)`

  Puts a value behind those that wait. Somebody who waits in `take` gets it.

- `?T take()`

  Waits until there is a value, and takes it out. Returns null when there is none and
  the queue was closed.

- `?T tryTake()`

  The same without waiting. Returns null if there is no value now.

- `void close()`

  Says that nothing will be added any more, so nobody has to wait for it.
