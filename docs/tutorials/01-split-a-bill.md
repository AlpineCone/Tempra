# 1. Split a bill

Four friends had dinner, and the bill is 84.50. How much does each one pay, with a tip? In this tutorial you write a program that asks for the numbers and answers that question to the cent.

**You learn:** running a program, names for values, numbers, text, questions to the user, loops, functions, and why money is not a number with a fraction.

**You need:** the [compiler](README.md#before-you-start), and nothing else. This is the place to start if you have never written a program.

## A program that says something

A program is a text file. Make a folder for your experiments, and in it a file `bill.tempra` with these lines:

<!-- file bill.tempra -->
```tempra
import std.console;

void main()
{
    console.printLine("Let us split the bill.");
}
```

Open a terminal in that folder, and run it. The line after the `$` is what you type, without the `$`. Below it is what you should see:

```console
$ tempra run bill.tempra
Let us split the bill.
```

Read the program from top to bottom:

- `import std.console;` asks for the part of the standard library that writes to the terminal and reads from it.
- `void main()` is where every program starts. The braces `{` and `}` hold what it does.
- `console.printLine(...)` writes one line. The text stands in quotes, and the statement ends with a `;`.

It is worth making a mistake on purpose now, because you will make some without a purpose later. Remove the `;` and run it again:

<!-- once replace bill.tempra: void main() -->
```tempra
void main()
{
    console.printLine("Let us split the bill.")
}
```
```console
$ tempra run bill.tempra
bill.tempra:5:48: error: Expected ';', found '}'.
  5 |     console.printLine("Let us split the bill.")
    |                                                ^
    = help: End the statement with ';'.
1 error.
```

The compiler tells you the file, the line, and the place in the line. Below, `help` says what to do. It did not run anything. A program with an error never starts, so nothing can go half wrong. Put the `;` back.

## Give names to values

Now let the program calculate. Replace `main` with this:

<!-- replace bill.tempra: void main() -->
```tempra
void main()
{
    val meal = 84.50;
    val people = 4;
    val tip = meal * 10 / 100;
    val total = meal + tip;
    console.printLine("With a tip of {tip} that is {total}.");
    console.printLine("Each of the {people} pays {total / 4}.");
}
```
```console
$ tempra run bill.tempra
With a tip of 8.45 that is 92.95.
Each of the 4 pays 23.2375.
```

`val` gives a name to a value. After that, you write the name wherever you mean the value. `*` multiplies and `/` divides, before `+` and `-`, as you learned it in school.

Inside of a text, braces are special: the program works out what is in them, and puts the result there. That can be a name, such as `{tip}`, or a calculation, such as `{total / 4}`.

Two things are not nice yet. Nobody pays 23.2375. And the 4 is there twice, so if a fifth friend comes, you have to remember to change both. Use the name instead:

<!-- once replace bill.tempra: console.printLine("Each -->
```tempra
    console.printLine("Each of the {people} pays {total / people}.");
```
```console
$ tempra run bill.tempra
bill.tempra:10:51: error: 'float64' and 'int32' cannot be combined. [mixed-types]
  10 |     console.printLine("Each of the {people} pays {total / people}.");
     |                                                   ^^^^^^^^^^^^^^
     = help: Convert one of them, as in 'cast<float64>(people)'.
1 error. Run 'tempra explain mixed-types' to learn more.
```

Every value has a *type*, which says what kind of thing it is. `84.50` has a fraction and is a `float64`. `4` is a whole number, an `int32`. Tempra does not mix the two by itself, because the difference matters: `7 / 2` is 3 for whole numbers, and 3.5 for those with a fraction. You say what you want with a `cast`, which turns a value into another type:

<!-- replace bill.tempra: console.printLine("Each -->
```tempra
    console.printLine("Each of the {people} pays {total / cast<float64>(people):.2}.");
```
```console
$ tempra run bill.tempra
With a tip of 8.45 that is 92.95.
Each of the 4 pays 23.24.
```

The `:.2` at the end of the braces means *two digits after the point*.

## Ask the user

Nobody wants to change a program for each dinner. Let it ask:

<!-- replace bill.tempra: void main() -->
```tempra
void main()
{
    console.print("How much was the meal? ");
    val answer = console.readLine() ?? return;
    val meal = answer.parse<float64>() catch (_)
    {
        console.printLine("'{answer}' is not a number.");
        return;
    };
    val tip = meal * 10 / 100;
    console.printLine("With a tip of {tip:.2} that is {meal + tip:.2}.");
}
```

<!-- typed: 84.50 -->
```console
$ tempra run bill.tempra
How much was the meal? 84.50
With a tip of 8.45 that is 92.95.
```

<!-- typed: a lot -->
```console
$ tempra run bill.tempra
How much was the meal? a lot
'a lot' is not a number.
```

There is a lot in these few lines, so take them one by one.

`console.print` is like `printLine`, but stays on the line, so that the answer stands behind the question.

`console.readLine()` waits until the user presses Enter, and gives you what they typed. But there may be no answer at all, for example if somebody closes the input. So the result is *a text, or nothing*. The `??` says what to do if there is nothing: here, `return` leaves `main`, and that ends the program.

`answer.parse<float64>()` reads the text as a number. That can fail, because people type all kinds of things. So the result is *a number, or an error*, and `catch` says what happens with an error. The `_` in the parentheses is the place for the name of the error. We do not need it, and `_` says so.

Try to leave the `catch` out. The program does not compile. In Tempra, you cannot forget that something may be missing or may fail, and that is where many bugs in other languages come from.

## Repeat until the answer is good

If somebody makes a typing mistake, the program gives up. It would be kinder to ask again. `while` repeats a block as long as its condition is true, and `while (true)` repeats until something leaves it.

We also have three questions to ask, and do not want to write this three times. So we give the work a name of its own. That is a *function*. Put this one behind `main`:

<!-- add bill.tempra -->
```tempra
/// Asks until the answer is a number that is not below the smallest one.
float64 askNumber(str question, float64 smallest)
{
    while (true)
    {
        console.print("{question} ");
        val answer = console.readLine() ?? panic("there is no more input");
        val number = answer.trim().parse<float64>() catch (_)
        {
            console.printLine("'{answer}' is not a number.");
            continue;
        };
        if (number >= smallest)
        {
            return number;
        }
        console.printLine("It has to be at least {smallest}.");
    }
}
```

The first line of a function says how to use it:

- `float64` is the type of what it gives back.
- `askNumber` is its name.
- `str question` and `float64 smallest` are what it needs. `str` is a text.

In it, `continue` jumps back to the start of the loop, and asks again. `return number;` leaves the function, and with it the loop, with a result. `if` runs its block only if the condition is true, and `>=` means *greater or equal*. `answer.trim()` is the text without spaces around it, so `" 12 "` is a good answer too.

`panic` stops the program with a message. It is for situations where going on makes no sense.

Now `main` becomes short, and reads almost like a sentence:

<!-- replace bill.tempra: void main() -->
```tempra
void main()
{
    val meal = askNumber("How much was the meal?", 0);
    val percent = askNumber("How many percent is the tip?", 0);
    val people = askNumber("How many people pay?", 1);
    val total = meal + meal * percent / 100;
    console.printLine("The total is {total:.2}, so each one pays {total / people:.2}.");
}
```

<!-- typed: 84.50 | ten | 10 | 0 | 4 -->
```console
$ tempra run bill.tempra
How much was the meal? 84.50
How many percent is the tip? ten
'ten' is not a number.
How many percent is the tip? 10
How many people pay? 0
It has to be at least 1.0.
How many people pay? 4
The total is 92.95, so each one pays 23.24.
```

The function stands below `main`, and `main` can use it anyway. The order in a file does not matter.

## Count the cents

Take a calculator: 4 times 23.24 is 92.96. The friends pay a cent too much. With 100.00 for three people, they would pay 33.33 each, and a cent would be missing. A program for money has to be exact.

There is a second problem, which is harder to see. A `float64` cannot hold every number exactly, just as you cannot write one third with digits after a point:

<!-- file cents.tempra -->
```tempra
import std.console;

void main()
{
    val coffee = 1.10;
    val cake = 2.20;
    console.printLine("{coffee + cake}");
    console.printLine("{coffee + cake == 3.30}");
}
```
```console
$ tempra run cents.tempra
3.3000000000000003
false
```

That is the same in nearly every language, and no problem for a distance or a temperature. For money, it is one. The solution is old and simple: count cents, and count them in whole numbers.

An `int64` is a whole number with enough room for every bill in the world. Add a function that turns the answer into cents, and one that writes cents as people know them. The first one uses another part of the library, and its `import` goes to the top of the file, next to the one that is there:

<!-- add bill.tempra -->
```tempra
import std.math;

/// Turns an amount such as 84.5 into cents.
int64 centsOf(float64 amount)
{
    return cast<int64>(math.round(amount * 100));
}
```

<!-- add bill.tempra -->
```tempra
/// Writes cents as an amount, such as 84.50.
string amountOf(int64 cents)
{
    return "{cents / 100}.{cents % 100:02}";
}
```

`math.round` gives the nearest whole number.

`amountOf` uses what whole numbers do when they are divided: `8450 / 100` is 84, and `%` gives what is left over, here 50. The `:02` writes at least two digits, with a 0 in front if needed, so 5 cents become `05`.

Now `main` can share fairly. If 9295 cents do not divide by 4, some cents are left over, and the first people pay one cent more:

<!-- replace bill.tempra: void main() -->
```tempra
void main()
{
    val meal = centsOf(askNumber("How much was the meal?", 0));
    val percent = askNumber("How many percent is the tip?", 0);
    val people = cast<int64>(askNumber("How many people pay?", 1));

    val total = meal + cast<int64>(math.round(cast<float64>(meal) * percent / 100));
    val share = total / people;
    val left = total % people;

    console.printLine("The total is {amountOf(total)}.");
    if (left == 0)
    {
        console.printLine("Each one pays {amountOf(share)}.");
    }
    else
    {
        console.printLine("{left} of you pay {amountOf(share + 1)}, and {people - left} pay {amountOf(share)}.");
    }
}
```

<!-- typed: 84.50 | 10 | 4 -->
```console
$ tempra run bill.tempra
How much was the meal? 84.50
How many percent is the tip? 10
How many people pay? 4
The total is 92.95.
3 of you pay 23.24, and 1 pay 23.23.
```

3 times 23.24 and 23.23 is 92.95, to the cent.

`else` is what happens if the condition of the `if` is false. `==` asks whether two values are equal, where a single `=` gives a name its value.

## Give it to your friends

`tempra run` builds the program and starts it. `tempra build` only builds it, and `-O2` makes the program as fast as it can be:

```console
$ tempra build -O2 bill.tempra
```

If all is well, it says nothing. There is a new file `bill` now, or `bill.exe` on Windows. It runs on every computer with the same system, and your friends do not need Tempra for it. In the terminal, `./bill` starts it.

## What you know now

| Written | Meaning |
|---|---|
| `val name = value;` | A name for a value |
| `"{a} and {b:.2}"` | A text with values in it |
| `float64`, `int32`, `int64`, `str` | Types: numbers with and without a fraction, and text |
| `cast<int64>(x)` | A value as another type |
| `a ?? b` | `a`, or `b` if there is nothing |
| `a catch (_) { … }` | `a`, or this if it failed |
| `while`, `continue`, `if`, `else` | Repeating and deciding |
| `type name(type parameter) { … }` | A function |

## Go on by yourself

1. Say `pays` if only one person pays the smaller share, and `pay` otherwise. `if (a) b else c` can stand inside of the braces of a text.
2. Not everybody drinks wine. Ask for the price of the drinks and how many people had some, and share only the rest among all.
3. Ask at the end whether there is another bill, and start again if the answer is `yes`. Texts are compared with `==` too.

The chapters [Values and variables](../guide.md#values-and-variables), [Decisions and loops](../guide.md#decisions-and-loops) and [Functions](../guide.md#functions) of the guide have more about all of this.

**Next:** [2. Learn with flash cards](02-flash-cards.md), where a program reads a file and remembers what you know.
