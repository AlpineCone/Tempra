# core.slices

Functions for slices. They need no import, and work on everything that has its items next to
each other: arrays, slices, lists, and strings for their bytes.

```tempra
import std.console;

struct Person
{
    string name;
    int32 age;
}

void main()
{
    var people = [Person { name = "Ada", age = 36 }, Person { name = "Bob", age = 7 }];
    people.sortBy((a, b) => a.age < b.age);
    console.printLine("{people[0].name} {people.any((person) => person.age > 30)}");

    val numbers = [4, 1, 3];
    console.printLine("{numbers.sum()} {numbers.largest() ?? 0} {numbers.contains(9)}");
}
```
```text
Bob true
8 4 false
```

| Name | What it is |
|---|---|
| [`swap`](#swap) | Lets two items change places. |
| [`reverse`](#reverse) | Puts the items in the opposite order. |
| [`fill`](#fill) | Gives every place the same value. |
| [`contains`](#contains) | Whether one of the items is equal to this. |
| [`find`](#find) | Where the item is for the first time, or null. |
| [`findWhere`](#findwhere) | Where the first item is for which the function gives true, or null. |
| [`any`](#any) | Whether the function gives true for one of the items. |
| [`all`](#all) | Whether the function gives true for every item. |
| [`sort`](#sort) | Sorts from the smallest to the largest. |
| [`sortBy`](#sortby) | Sorts so that no item comes before an earlier one. |
| [`findSorted`](#findsorted) | Where the wanted item is, or would have to be put, in items that are sorted. |
| [`smallest`](#smallest) | The smallest item, or null if there are none. |
| [`largest`](#largest) | The largest item, or null if there are none. |
| [`sum`](#sum) | All items added up. |

## Slices

### swap

```tempra declaration
void swap<T>(this []var T items, usize first, usize second)
```

Lets two items change places.

### reverse

```tempra declaration
void reverse<T>(this []var T items)
```

Puts the items in the opposite order.

### fill

```tempra declaration
void fill<T : Copyable>(this []var T items, T value)
```

Gives every place the same value.

### contains

```tempra declaration
bool contains<T : Equatable>(this []T items, T wanted)
```

Whether one of the items is equal to this.

### find

```tempra declaration
?usize find<T : Equatable>(this []T items, T wanted)
```

Where the item is for the first time, or null.

### findWhere

```tempra declaration
?usize findWhere<T>(this []T items, bool(T) test)
```

Where the first item is for which the function gives true, or null.

### any

```tempra declaration
bool any<T>(this []T items, bool(T) test)
```

Whether the function gives true for one of the items.

### all

```tempra declaration
bool all<T>(this []T items, bool(T) test)
```

Whether the function gives true for every item.

### sort

```tempra declaration
void sort<T : Ordered>(this []var T items)
```

Sorts from the smallest to the largest. Equal items keep their order.

### sortBy

```tempra declaration
void sortBy<T>(this []var T items, bool(T, T) comesBefore)
```

Sorts so that no item comes before an earlier one. Items of which neither comes
first keep their order.

    people.sortBy((a, b) => a.age < b.age);

### findSorted

```tempra declaration
usize findSorted<T : Ordered>(this []T items, T wanted)
```

Where the wanted item is, or would have to be put, in items that are sorted. That
is in front of all that are not smaller.

### smallest

```tempra declaration
?T smallest<T : Ordered + Copyable>(this []T items)
```

The smallest item, or null if there are none.

### largest

```tempra declaration
?T largest<T : Ordered + Copyable>(this []T items)
```

The largest item, or null if there are none.

### sum

```tempra declaration
T sum<T : Number>(this []T items)
```

All items added up. It is 0 if there are none.
