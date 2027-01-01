# core.collections

Lists, maps and sets. They are always there, without an import.

```tempra
import std.console;

void main()
{
    var List<string> names = ["Cleo", "Ada"];
    names.add("Bob");
    names.sort();
    console.printLine(names.join(", "));

    var ages = Map<string, int32>();
    ages.set("Ada", 36);
    *ages.getOrAdd("Ada", 0) += 1;
    for (name, age in ages)
    {
        console.printLine("{name} is {age}.");
    }

    var Set<int32> seen = [3, 5];
    console.printLine("{seen.add(3)} {seen.add(8)} {seen.length}");
}
```
```text
Ada, Bob, Cleo
Ada is 37.
false true 3
```

An item that is read with `list[2]` stays in the list. The program stops if there is no such
item, and `at` gives null instead. While something points into a list, the compiler does not
let anybody change that list.

| Name | What it is |
|---|---|
| [`List`](#list) | Values in a row, which can grow. |
| [`addAll`](#addall) | Adds copies of all the items. |
| [`toList`](#tolist) | A list with copies of the items. |
| [`MapEntries`](#mapentries) | The keys and values of a map, in the same order. |
| [`VarMapEntries`](#varmapentries) | The same for values that can be changed. |
| [`Map`](#map) | Values that are found by a key. |
| [`Set`](#set) | Values without duplicates. |

## Lists

### List

```tempra declaration
struct List<T> : unsafe Sendable, VarSequence<T>
```

Values in a row, which can grow. It works wherever a slice does.

    var List<int32> numbers = [3, 1];
    numbers.add(2);
    numbers.sort();
    for (number in numbers) { ... }

- `this()`

  An empty list, which needs no memory yet.

- `this(own []T items)`

  Takes over items that are already in memory of their own.

- `own []T toItems() own`

  Gives the items away, in memory of their own.

- `List<T> clone()`

  A second list with copies of the items. They need [`Cloneable`](core.basics.md#cloneable), unless a plain copy copies them.

- `usize length`

  How many items there are.

- `bool isEmpty`

  Whether there are none.

- `[]T view()`

  All items, borrowed. That happens by itself where a slice is wanted.

- `[]var T varView() var`

  The same for items that can be changed.

- `?*T first()`

  The first item, or null.

- `?*T last()`

  The last item, or null.

- `?*T at(usize index)`

  The item at a position, or null if there are not that many.

- `void reserve(usize length) var`

  Makes space for this many items, so that adding them moves nothing.

- `bool tryReserve(usize length) var`

  The same, but returns false if there is not enough memory.

- `void add(own T item) var`

  Puts an item at the end.

- `bool tryAdd(own T item) var`

  The same, but returns false if there is not enough memory.

- `void insert(usize index, own T item) var`

  Puts an item in front of the one at a position.

- `void insertAll(usize index, own List<T> items) var`

  Puts all items of another list in front of the one at a position.

- `T removeAt(usize index) var`

  Takes an item out, and moves those behind it.

- `void removeRange(usize first, usize end) var`

  Removes the items from one position up to another one, without that one.

- `T swapRemoveAt(usize index) var`

  Takes an item out, and puts the last one in its place. That is fast, but
  changes the order.

- `?T removeLast() var`

  Takes the last item out. Null if the list is empty.

- `usize removeWhere(bool(T) test) var`

  Removes the items for which the function gives true. Returns how many.

- `void shorten(usize length) var`

  Removes the items from this position on.

- `void clear() var`

  Removes all items. The memory stays, for what comes next.

### addAll

```tempra declaration
void addAll<T : Copyable>(this var List<T> list, []T items)
```

Adds copies of all the items.

### toList

```tempra declaration
List<T> toList<T : Copyable>(this []T items)
```

A list with copies of the items.

## Maps

### MapEntries

```tempra declaration
ref struct MapEntries<K, V>
```

The keys and values of a map, in the same order.

- `[]K keys`

  All keys.

- `[]V values`

  The value for each key, at the same index.

### VarMapEntries

```tempra declaration
ref struct VarMapEntries<K, V>
```

The same for values that can be changed.

- `[]K keys`

  All keys, which cannot change.

- `[]var V values`

  The value for each key, at the same index.

### Map

```tempra declaration
struct Map<K : Hashable, V>
```

Values that are found by a key. The keys keep the order in which they were added,
until one is removed: then the last one takes its place.

    var ages = Map<string, int32>();
    ages.set("Ada", 36);
    *ages.getOrAdd("Ada", 0) += 1;
    val age = ages.get("Ada") ?? return;

- `this()`

  An empty map, which needs no memory yet.

- `usize length`

  How many keys there are.

- `bool isEmpty`

  Whether there are none.

- `Map<K, V> clone()`

  A second map with copies of the keys and values, in the same order.

- `[]K keys()`

  All keys. The value of `keys()[i]` is `values()[i]`.

- `[]V values()`

  All values, in the order of `keys`.

- `[]var V varValues() var`

  The same for values that can be changed.

- `MapEntries<K, V> entries()`

  What `for (key, value in map)` goes over.

- `VarMapEntries<K, V> varEntries() var`

  The same for values that can be changed, as in `for (key, var value in map)`.

- `?*V get(K key)`

  The value for a key, or null.

- `?*var V getVar(K key) var`

  The same for a value that can be changed.

- `bool contains(K key)`

  Whether there is a value for this key.

- `void set(own K key, own V value) var`

  Puts a value in, in place of the old one if there is one.

- `bool add(own K key, own V value) var`

  Puts a value in, if there is none for the key yet. Returns false if there is.

- `*var V getOrAdd(own K key, own V value) var`

  The value for a key, which is added if there is none.

- `?V remove(K key) var`

  Takes the value for a key out. Null if there is none.

- `void clear() var`

  Removes everything.

## Sets

### Set

```tempra declaration
struct Set<T : Hashable> : Sequence<T>
```

Values without duplicates. They keep the order in which they were added, until one
is removed: then the last one takes its place.

- `this()`

  An empty set.

- `usize length`

  How many values there are.

- `bool isEmpty`

  Whether there are none.

- `Set<T> clone()`

  A second set with copies of the values, in the same order.

- `[]T view()`

  All values, borrowed.

- `bool contains(T value)`

  Whether the value is there.

- `bool add(own T value) var`

  Returns false if the value was already there.

- `bool remove(T value) var`

  Returns false if the value was not there.

- `void clear() var`

  Removes everything.

- `bool operator ==(Set<T> other)`

  Two sets are equal if they have the same values, in any order.
