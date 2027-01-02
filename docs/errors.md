# Errors explained

The compiler puts a name in brackets behind most errors, such as `[immutable]`. This page has a section for each of these names: what the rule is, why it is there, a program that breaks it, and one that is right. `tempra explain immutable` shows the same section in the terminal, and editors link to it.

Start with the first error of a file. Later ones are often only there because of it. The [reference](reference.md) describes the whole language.

## Variables

### declaration

A declaration has either a type or `val`, which finds the type by itself. `var` in front allows changes, with a type or without one.

```tempra
val int32 count = 3; // Error: Expected '=', found 'count'.
```

```tempra
val count = 3; // An int32, which never changes.
int32 size = 4; // The same, with the type written out.
var total = 0; // This one can change.
total += count + size;
```

### immutable

Everything is immutable unless it says `var`. So whoever reads the code knows that a name without it always means the same value. This also counts for parameters, for the elements of a list, and for the fields of an object.

```tempra
val count = 1;
count += 1; // Error: Cannot assign to 'count', because it is immutable.
```

```tempra
var count = 1;
count += 1;
```

A method needs `var` behind its parentheses to change its object.

```tempra
struct Counter
{
    int32 count;

    void add() { count += 1; } // Error: Cannot assign to 'count', because this method only reads its object.
}
```

```tempra
struct Counter
{
    int32 count;

    void add() var { count += 1; }
}
```

The same goes for what is behind a pointer that can only read. Others may have the same pointer, so a `*var` that is reached through it cannot change anything.

```tempra
ref struct Writer
{
    *var List<int32> out;

    void write(int32 number) { out.add(number); } // Error: Cannot call 'add' on 'out', because it is reached through a read-only pointer.
}
```

```tempra
ref struct Writer
{
    *var List<int32> out;

    void write(int32 number) var { out.add(number); }
}
```

### uninitialized

A variable needs a value before it is read, on every way that leads there. There is no hidden 0.

```tempra
val isWarm = true;
int32 degrees;
if (isWarm)
{
    degrees = 25;
}
val shown = degrees; // Error: 'degrees' may have no value here.
```

```tempra
val isWarm = true;
val degrees = if (isWarm) 25 else 5;
```

### duplicate-name

A name stands for one thing. A variable cannot hide another one of the same function, because it would be easy to use the wrong one.

```tempra
val size = 1;
val size = 2; // Error: 'size' is already declared in this function.
```

```tempra
val size = 1;
val newSize = 2;
```

To give a variable another value, declare it with `var`, and assign with `size = 2;`.

### unknown-name

Nothing has this name here. It may be spelled in another way, stand in a module that is not imported, or belong to a block that has ended.

```tempra
val length = 3;
val twice = lenght * 2; // Error: There is nothing named 'lenght' here.
```

```tempra
val length = 3;
val twice = length * 2;
```

Upper and lower case are different, so `Length` is another name than `length`.

### unknown-member

The type, module or enum has nothing with this name. The error suggests a similar name if there is one. In editors, a list of all members opens behind the `.`.

```tempra
val name = "Ada";
val size = name.size; // Error: 'str' has no member named 'size'.
```

```tempra
val name = "Ada";
val size = name.length;
```

### private-name

A declaration without `public` or `internal` can be used only in its own file. `internal` allows the whole project, and `public` everybody. So a file can change what is private without breaking others. There is no word `private`, because that is the usual case.

```tempra
private int32 count() { return 1; } // Error: There is no 'private'.
```

```tempra
int32 count() { return 1; } // Only for this file.
public int32 countAll() { return count(); } // For everybody.
```

`public { ... }` and `internal { ... }` open everything between the braces.

```tempra
public
{
    int32 one() { return 1; }
    int32 two() { return 2; }
}
```

### unused

Nothing uses this variable, import or value. That is a warning, as it often shows a mistake, such as a wrong name. If it is right, `_` instead of the name says so.

```tempra
import std.console;

void main()
{
    for (_ in 0..3)
    {
        console.printLine("Hello");
    }
}
```

## Types and numbers

### type-mismatch

The place needs one type, and the value has another. Types convert by themselves only if no value can get lost, such as from `int32` to `int64`.

```tempra
int64 large = 5;
int32 small = large; // Error: Expected 'int32', found 'int64'.
```

```tempra
int64 large = 5;
int32 small = cast<int32>(large); // Stops the program if the number does not fit.
```

`str` and `string` are different too: a `str` only looks at a text, and a `string` owns one. `string(text)` makes a copy that is owned.

```tempra
str name = "Ada";
string copy = string(name);
```

### mixed-types

An operator needs the same type on both sides, or one that holds all values of the other. With `int32` and `float64`, or `int32` and `uint32`, the compiler would have to guess what is meant.

```tempra
val count = 3;
val price = 2.5;
val total = count * price; // Error: 'int32' and 'float64' cannot be combined.
```

```tempra
val count = 3;
val price = 2.5;
val total = cast<float64>(count) * price;
```

### number-range

Every type of number holds only a certain range: an `int8` from -128 to 127, and a `uint8` from 0 to 255. The compiler reports a number that does not fit, instead of cutting it off.

```tempra
uint8 level = 300; // Error: 300 does not fit in 'uint8'.
```

```tempra
uint16 level = 300;
```

### type-syntax

Everything that belongs to a type stands in front of the name of the variable, and reads from left to right: `[]int32` is a slice of numbers, `?int32` a number or null, and `*int32` a pointer to a number.

```tempra
int32[3] numbers = [1, 2, 3]; // Error: The brackets of an array type come before the type of the elements.
```

```tempra
[3]int32 numbers = [1, 2, 3];
```

### cannot-infer

`val` takes the type from the value, but some values fit many types, such as `null`, `[]`, `.{ x = 1 }` or a short function whose parameters have no types.

```tempra
val nothing = null; // Error: The type of 'null' cannot be inferred here.
```

```tempra
?int32 nothing = null;
```

### not-a-value

The name stands for a type or a module, and the place needs a value.

```tempra
val kind = int32; // Error: Expected a value, found the type 'int32'.
```

```tempra
val number = cast<int32>(5);
val name = typeName<int32>();
```

### recursive-type

A value lies in memory with all of its fields. If one of them were of the same type, it would need endless space. A pointer has a fixed size, so a list or tree holds pointers.

```tempra
struct Node
{
    int32 value;
    ?Node next; // Error: 'Node' would contain itself.
}
```

```tempra
struct Node
{
    int32 value;
    ?own *Node next;
}
```

## Conditions and loops

### condition

A condition is a `bool`. A number, a pointer or a text is none, so the code says what it asks for.

```tempra
val count = 3;
if (count) // Error: A condition must be a 'bool', found 'int32'.
{
}
```

```tempra
val count = 3;
if (count != 0)
{
}
```

### assignment-in-condition

`=` stores a value, and `==` compares two of them. An assignment is not a value, so the two cannot be mixed up by accident.

```tempra
var count = 3;
if (count = 3) // Error: '=' assigns a value and cannot be used as a condition.
{
}
```

```tempra
var count = 3;
if (count == 3)
{
}
```

### conditional-value

An `if` with `else` can be a value, which other languages write with `? :`. Both branches must give one.

```tempra
val count = 3;
val word = count == 1 ? "file" : "files"; // Error: There is no '? :' operator.
```

```tempra
val count = 3;
val word = if (count == 1) "file" else "files";
```

### for-loop

`for` goes through a range, a list or anything else that has items. A range such as `0..3` has the numbers 0, 1 and 2, without the end. There is no form with three parts, as `while` does the same.

```tempra
for (var i = 0; i < 3; i += 1) // Error: Tempra has no 'for' loop with three parts.
{
}
```

```tempra
for (i in 0..3)
{
}
for (i, name in ["Ada", "Alan"]) // The number of the item, and the item.
{
}
```

### increment

There is no `++` and no `--`. `+= 1` does the same, and does not raise the question whether the value before or after the change counts.

```tempra
var count = 0;
count++; // Error: There is no '++' operator.
```

```tempra
var count = 0;
count += 1;
```

### missing-case

A `switch` handles every possible value, so that nothing is forgotten when an enum gets a new one. `else` takes all that have no case.

A case with a condition, such as `.Box(w, h) if (w == h)`, does not count, as the condition can be false. Where nothing else can be meant, `val .Circle(r) = shape else return;` looks for one value only, and leaves with all others.

```tempra
enum Light { Red, Yellow, Green }

bool canGo(Light light)
{
    return switch (light) // Error: This 'switch' has no case for '.Yellow'.
    {
        .Red => false,
        .Green => true,
    };
}
```

```tempra
enum Light { Red, Yellow, Green }

bool canGo(Light light)
{
    return switch (light)
    {
        .Green => true,
        else => false,
    };
}
```

### unreachable-case

The cases before this one take all of its values, so it can never run. Often it is there twice, or stands below `else`.

```tempra
val count = 3;
switch (count)
{
    1 => {},
    1 => {}, // Error: This case can never match, because earlier ones already cover it.
    else => {},
}
```

```tempra
val count = 3;
switch (count)
{
    1 => {},
    2 => {},
    else => {},
}
```

### unreachable-code

The statement before this one always leaves the block, with `return`, `fail`, `break`, `continue`, or a loop without an end.

```tempra
int32 five()
{
    return 5;
    val six = 6; // Error: This code can never run.
}
```

```tempra
int32 five()
{
    val six = 6;
    return six - 1;
}
```

### no-effect

The expression works something out, and then nobody uses the result. Only assignments and calls are statements of their own.

```tempra
var count = 1;
count + 1; // Error: This expression has no effect.
```

```tempra
var count = 1;
count = count + 1;
```

## Text

### text-format

Values stand in a text in braces, and `+` does not join texts. Behind a `:` stands how the value looks: `{price:.2}` has two digits behind the point, `{name:<10}` is filled up to 10 characters, and `{number:x}` is hexadecimal.

```tempra
val name = "Ada";
val greeting = "Hello, " + name; // Error: '+' does not work on 'str'.
```

```tempra
val name = "Ada";
val greeting = string("Hello, {name}");
```

A brace that belongs to the text is written twice, as in `"{{"`.

A struct, or an enum with data, can stand in a text if it says so: `struct Point : Formattable`. It is written with all its fields, or as its own method `format` says.

### text-literal

A text stands in double quotes, and a single character in single ones. A text over several lines stands in three quotes on each side.

```tempra
val word = 'Hello'; // Error: A character literal holds exactly one character.
```

```tempra
val word = "Hello";
val letter = 'H';
```

## Functions

### function-syntax

A function begins with the type of its result, followed by its name and the parameters, each with its type in front. There is no word such as `func` for it, and `void` means that there is no result. The short form for a function as a value is `(int32 x) => x * 2`.

Behind a `=>` stands a single value, a call or an assignment: `int32 twice(int32 x) => x * 2;`. There is no `return` in it, and a body in braces has no `=>` in front.

```tempra
void count() -> int32 // Error: The type of the result is written before the name.
{
    return 1;
}
```

```tempra
int32 count()
{
    return 1;
}
```

### wrong-arguments

The arguments of a call must fit the parameters: the same number, in the same order, and with fitting types. Only parameters with a default, such as `int32 width = 80`, can be left out.

```tempra
int32 add(int32 a, int32 b) { return a + b; }

void main()
{
    _ = add(1); // Error: The argument for the parameter 'b' is missing.
}
```

```tempra
int32 add(int32 a, int32 b) { return a + b; }

void main()
{
    _ = add(1, 2);
}
```

### ambiguous-call

Several functions with this name fit equally well, so the compiler cannot choose. An argument with a clear type decides.

```tempra
void show(int8 number) {}
void show(uint8 number) {}

void main()
{
    show(5); // Error: This call of 'show' is ambiguous.
}
```

```tempra
void show(int8 number) {}
void show(uint8 number) {}

void main()
{
    show(cast<uint8>(5));
}
```

### mutable-argument

A function gets its arguments only for reading. With `var` in front of a parameter, it can change the variable of the caller, and then `var` stands at the call as well. So everybody who reads the call sees that the variable may be different afterwards.

```tempra
void double(var int32 number) { number *= 2; }

void main()
{
    var size = 4;
    double(size); // Error: This call can change the argument, so the argument needs 'var'.
}
```

```tempra
void double(var int32 number) { number *= 2; }

void main()
{
    var size = 4;
    double(var size);
}
```

### missing-return

A function with a result must return a value on every way through it.

```tempra
int32 sign(int32 number) // Error: 'sign' must return 'int32' on every path.
{
    if (number < 0)
    {
        return -1;
    }
}
```

```tempra
int32 sign(int32 number)
{
    if (number < 0)
    {
        return -1;
    }
    return 1;
}
```

### missing-body

A function has a body in braces, even if that is empty. Only the methods of an interface, `abstract` methods, and functions of C have none.

```tempra
void draw(); // Error: 'draw' has no body.
```

```tempra
void draw()
{
}
```

### unused-result

The function gives something back that is lost here. That is often a mistake, for example with a function that returns a new text and leaves the old one as it is. `_ =` says that it is meant.

```tempra
int32 half(int32 number) { return number / 2; }

void main()
{
    half(8); // Error: The result of this call is not used.
}
```

```tempra
int32 half(int32 number) { return number / 2; }

void main()
{
    val result = half(8);
    _ = half(result);
}
```

## Null and errors

### optional

`?int32` is a number or null. Before it can be used as a number, the code must say what happens with null. `??` gives another value, and after a comparison with null the compiler knows that there is one.

```tempra
?int32 found = 5;
val next = found + 1; // Error: '+' does not work on '?int32'.
```

```tempra
?int32 found = 5;
val next = (found ?? 0) + 1;
if (found != null)
{
    val more = found + 1;
}
```

What the compiler knows about a value ends when something may have changed it. A short function can do that too.

```tempra
var ?int32 found = 5;
if (found != null)
{
    val forget = () => { found = null; };
    forget();
    val more = found + 1; // Error: 'found' may be null here, because it can change after it was compared with null.
}
```

```tempra
var ?int32 found = 5;
if (found != null)
{
    val number = found;
    val forget = () => { found = null; };
    forget();
    val more = number + 1;
}
```

### null-check

`val` in a condition asks whether there is a value, and names it: `if (val user = find(id))`. So the value must be one that can be null. With `??`, there would always be one, and nothing to ask.

```tempra
?int32 find(str name) { return if (name == "Ada") 36 else null; }

void main()
{
    if (val age = find("Ada") ?? 18) // Error: '??' needs parentheses in a condition that names its value.
    {
    }
}
```

```tempra
?int32 find(str name) { return if (name == "Ada") 36 else null; }

void main()
{
    if (val age = find("Ada") && age > 18)
    {
    }
    val sure = find("Ada") ?? return;
}
```

### unhandled-error

A function whose result type has a `!` can fail. `try` passes the error on to the caller, which only works in a function that can fail itself. `catch` handles the error where it happens.

```tempra
enum LoadError { NotFound }

!int32 load(bool isThere)
{
    if (!isThere)
    {
        fail LoadError.NotFound;
    }
    return 5;
}

void main()
{
    int32 value = load(true); // Error: Expected 'int32', found 'LoadError!int32'.
}
```

```tempra
enum LoadError { NotFound }

!int32 load(bool isThere)
{
    if (!isThere)
    {
        fail LoadError.NotFound;
    }
    return 5;
}

!int32 loadTwice()
{
    return try load(true) + try load(true);
}

void main()
{
    int32 value = load(true) catch (_) 0;
}
```

### cannot-fail

`try`, `catch`, `fail` and `errdefer` only make sense where something can fail. A function can if its result type has a `!`.

```tempra
int32 five() { return 5; }

void main()
{
    val number = five() catch (_) 0; // Error: This cannot fail, so there is no error to catch.
}
```

```tempra
int32 five() { return 5; }

void main()
{
    val number = five();
}
```

## Ownership

### moved-value

A value that owns memory, such as a `string` or a `List`, has exactly one owner, which releases it at the end. To assign it to another variable, to return it, or to pass it to a parameter with `own` moves it there, and the old name is empty. So nothing is released twice, and nothing is copied without a word in the code.

```tempra
void main()
{
    val name = string("Ada");
    val other = name;
    val length = name.length; // Error: 'name' was moved.
}
```

```tempra
void main()
{
    val name = string("Ada");
    val other = name.clone(); // A copy.
    val length = name.length;
}
```

A parameter without `own` only borrows, so its function cannot move the value on.

```tempra
void keep(own string text) {}

void pass(string text)
{
    keep(text); // Error: 'text' is borrowed from the caller and cannot be moved.
}
```

```tempra
void keep(own string text) {}

void pass(own string text)
{
    keep(text);
}
```

### borrow-conflict

While something points to a value, the value cannot be changed, moved or ended. Otherwise the pointer could lead to memory that is gone: a list that grows, for example, moves its items to another place. The borrowing ends with the last use of the pointer.

```tempra
List<int32> all = [1, 2, 3];
var numbers = all.toList();
val first = &numbers[0];
numbers.add(4); // Error: 'numbers' cannot be changed here, because it is borrowed.
val sum = *first + 1;
```

```tempra
List<int32> all = [1, 2, 3];
var numbers = all.toList();
val first = numbers[0]; // A copy of the number.
numbers.add(4);
val sum = first + 1;
```

A loop borrows its list too. To add or remove items in the loop, collect the changes and make them after it.

### dangling-pointer

A pointer cannot live longer than what it points to. A variable of a function ends with the function, so its address cannot be returned or stored outside.

```tempra
*int32 number()
{
    val five = 5;
    return &five; // Error: The result would point to 'five', which ends with the function.
}
```

```tempra
int32 number()
{
    val five = 5;
    return five;
}
```

### borrowed-field

A `struct` that keeps a `str`, a slice or a pointer could outlive what that leads to. So an ordinary struct owns what is in it. A `ref struct` may keep such pointers, and then the compiler makes sure that it ends in time.

```tempra
struct Person
{
    str name; // Error: 'Person' would keep a pointer to something that it does not own.
}
```

```tempra
struct Person
{
    string name;
}
```

### missing-from

The result of a function can point into one of its parameters. If there is more than one that comes into question, `from` tells which one it is. So the caller knows how long the result can be used.

```tempra
str first(str a, str b) from b
{
    return a; // Error: The result may point into 'a', but the function does not say so.
}
```

```tempra
str first(str a, str b) from a
{
    return a;
}
```

### clone

`clone()` makes a second value that shares nothing with the first one. For a type that declares `Cloneable`, the compiler writes it, if every field can be copied. It cannot know how to do that for a struct with a destructor, which would close the same file twice, or for a raw pointer. And a second `*var` to the same value would let two owners change it.

```tempra
struct Window
{
    int32 handle;
    ~this() {}
}
struct Game : Cloneable // Error: 'Game' cannot get a method 'clone' by itself, because the field 'window' has the type 'Window', which has no 'clone'.
{
    Window window;
}
```

```tempra
struct Window : Cloneable
{
    int32 handle;
    public Window clone() { return Window { handle = handle + 1 }; } // Opens another one.
    ~this() {}
}
struct Game : Cloneable
{
    Window window;
}
```

### destructor

A destructor `~this()` runs by itself when an object ends. It has no parameters and no result. Nothing can be moved out of a type with a destructor, as that still needs its fields.

```tempra
struct File
{
    int32 number;

    ~this(int32 mode) {} // Error: A destructor cannot have parameters.
}
```

```tempra
struct File
{
    int32 number;

    ~this() {}
}
```

## Structs, classes and interfaces

### missing-field

A value of a struct needs all of its fields, except for those with a default. So nothing is empty by accident.

```tempra
struct Point { int32 x; int32 y; }

void main()
{
    val point = Point { x = 1 }; // Error: The field 'y' needs a value.
}
```

```tempra
struct Point { int32 x; int32 y = 0; }

void main()
{
    val point = Point { x = 1 };
}
```

### constructor

A constructor is called `this`, and gives every field a value before it uses the object. A type without a constructor is made by naming its fields.

```tempra
struct Circle
{
    float64 radius;
    float64 area;

    public this(float64 radius)
    {
        this.radius = radius;
    } // Error: The constructor does not always give 'area' a value.
}
```

```tempra
struct Circle
{
    float64 radius;
    float64 area;

    public this(float64 radius)
    {
        this.radius = radius;
        this.area = 3.14 * radius * radius;
    }
}
```

### static-method

An ordinary method works on an object, as in `circle.grow()`. A `static` one belongs to the type, and is called as `Circle.unit()`.

```tempra
struct Counter
{
    int32 count;

    bool isEmpty() { return count == 0; }
}

void main()
{
    val isEmpty = Counter.isEmpty(); // Error: 'isEmpty' is a method and needs an object.
}
```

```tempra
struct Counter
{
    int32 count;

    bool isEmpty() { return count == 0; }
}

void main()
{
    val counter = Counter { count = 1 };
    val isEmpty = counter.isEmpty();
}
```

### class-objects

An object of a class lives on the heap, because its real type can be larger than the one in the code. So it is made with `new`, and used through a pointer: `own *Shape` owns it, and `*Shape` borrows it. A `struct` has no such rules, and is the better choice without inheritance.

```tempra
class Shape
{
    public this() {}
}

void main()
{
    Shape shape = new Shape(); // Error: A variable is a value, but objects of the class 'Shape' are used only through a pointer.
}
```

```tempra
class Shape
{
    public this() {}
}

void main()
{
    own *Shape shape = new Shape();
}
```

### base-class

A class can derive from one other class, if that is `open` or `abstract`. A class without these words can count on nobody changing what it does.

```tempra
class Shape {}
class Circle : Shape {} // Error: 'Shape' is not open, so it cannot be a base class.
```

```tempra
open class Shape {}
class Circle : Shape {}
```

### abstract-class

An `abstract` class describes what its objects have in common, but leaves some methods open. So there are only objects of the classes that derive from it.

```tempra
abstract class Shape
{
    public this() {}
    public abstract float64 area();
}

void main()
{
    val shape = new Shape(); // Error: 'Shape' is abstract, so no objects of it can be created.
}
```

```tempra
abstract class Shape
{
    public this() {}
    public abstract float64 area();
}

class Square : Shape
{
    public this() : base() {}
    public override float64 area() { return 1.0; }
}

void main()
{
    val shape = new Square();
}
```

### override

A method that others can replace is `virtual` or `abstract`, and the one that replaces it says `override`. So a wrong name or parameter does not make a second method by accident.

```tempra
open class Animal
{
    public virtual str sound() { return "..."; }
}

class Dog : Animal
{
    public override str sounds() { return "Woof"; } // Error: 'sounds' has nothing to override.
}
```

```tempra
open class Animal
{
    public virtual str sound() { return "..."; }
}

class Dog : Animal
{
    public override str sound() { return "Woof"; }
}
```

### missing-method

A type that names an interface promises to have all of its methods, with the same parameters and results.

```tempra
interface Shape
{
    float64 area();
}

struct Square : Shape // Error: 'Square' does not implement the method 'area' of 'Shape'.
{
    float64 side;
}
```

```tempra
interface Shape
{
    float64 area();
}

struct Square : Shape
{
    float64 side;

    float64 area() { return side * side; }
}
```

### missing-interface

Generic code can use only what the interfaces of its type parameters promise. The compiler checks that where the code is written, and not only where it is used.

```tempra
T largest<T>(T a, T b)
{
    return if (a > b) a else b; // Error: '>' does not work on 'T'.
}
```

```tempra
T largest<T : Number>(T a, T b)
{
    return if (a > b) a else b;
}
```

### interface-value

Types with the same interface can have different sizes, so an interface alone cannot be a variable or a parameter. A pointer works for all of them at run time, and a type parameter makes a function for each type.

```tempra
interface Shape { float64 area(); }

float64 twice(Shape shape) { return shape.area() * 2.0; } // Error: 'Shape' is an interface.
```

```tempra
interface Shape { float64 area(); }

float64 twice(*Shape shape) { return shape.area() * 2.0; }
float64 half<S : Shape>(S shape) { return shape.area() / 2.0; }
```

### generic-arguments

A generic type needs its type arguments, as in `List<int32>`. For a function, the compiler finds them from the arguments of the call, if they tell enough.

```tempra
List numbers = [1, 2]; // Error: 'List' needs type arguments.
```

```tempra
List<int32> numbers = [1, 2];
```

### union

The fields of a `union` share the same memory, as in C. Only the one that was written last has a meaning, and nothing remembers which one that is. An `enum` with data does, and is safe.

```tempra
union Number { int32 whole; float32 real; }

void main()
{
    val number = Number { whole = 1 };
    val real = number.real; // Error: Reading 'real' is unsafe, because it is a field of a union.
}
```

```tempra
enum Number { Whole(int32 value), Real(float32 value) }

void main()
{
    val Number = Number.Whole(1);
}
```

## Lists

### index-range

The first item has the number 0, so a list of 3 items has the numbers 0, 1 and 2. For an array, the compiler knows the length and checks numbers at once. All other indexes are checked while the program runs.

```tempra
val numbers = [10, 20, 30];
val last = numbers[3]; // Error: This index is outside the array, which has 3 elements.
```

```tempra
val numbers = [10, 20, 30];
val last = numbers[numbers.length - 1];
```

## Modules

### unknown-module

`import` needs the name of a module: `std.console` for one of the library, and the path of the file for one of the project, with `.` instead of `/`. Afterwards, the last part of the name leads to what is in it.

```tempra
import std.consle; // Error: The standard library has no module 'std.consle'.
```

```tempra
import std.console;

void main()
{
    console.printLine("Hello");
}
```

## Special code

### compile-time

Some values must be known before the program runs, such as the length of an array, the value of a global variable, or a type. They can use literals, `comptime` variables, and calls of functions that work without files, time or C.

```tempra
int32 five() { return 5; }

void main()
{
    val count = five();
    comptime val size = count * 2; // Error: 'count' is known only while the program runs.
}
```

```tempra
int32 five() { return 5; }

void main()
{
    comptime val count = five();
    comptime val size = count * 2;
}
```

### thread-safety

Two threads must not change the same value at the same time. So a thread gets values of its own, or uses a type that is made for several threads, such as `Atomic` or `Locked`.

```tempra
var count = 0;

void add()
{
    count += 1; // Error: Using 'count' is unsafe, because all threads can change it at once.
}
```

```tempra
import std.atomics;

val count = atomics.Atomic<int32>(0);

void add()
{
    _ = count.add(1);
}
```

### unsafe-code

The compiler checks that every pointer leads to a value that is still there. It cannot do that for raw pointers, assembly and functions of C. `unsafe` marks the places where the author has to make sure of it.

```tempra
val number = 5;
raw *int32 address = &number;
val copy = *address; // Error: Reading through a raw pointer is unsafe.
```

```tempra
val number = 5;
raw *int32 address = &number;
val copy = unsafe *address; // 'number' is still there.
```
