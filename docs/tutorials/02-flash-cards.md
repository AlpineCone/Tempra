# 2. Learn with flash cards

The best way to learn words is an old one: a stack of cards with a question on one side and the answer on the other. A card that you got wrong goes back into the stack. In this tutorial you write that as a program, with your cards in a text file.

**You learn:** lists, structs, reading files, taking texts apart, passing errors on, and starting a program with arguments.

**You need:** [the first tutorial](01-split-a-bill.md), or some practice in another language.

## A list of questions

Begin with a few words right in the program. Make a file `cards.tempra`:

<!-- file cards.tempra -->
```tempra
import std.console;

void main()
{
    val words = ["Hund", "Katze", "Vogel"];
    for (word in words)
    {
        console.printLine("What is '{word}' in English?");
    }
    console.printLine("These were {words.length} words.");
}
```
```console
$ tempra run cards.tempra
What is 'Hund' in English?
What is 'Katze' in English?
What is 'Vogel' in English?
These were 3 words.
```

`[...]` puts values in a row. `for (word in words)` goes through them one after the other. In each round, `word` is the next one, until there are no more. `words.length` says how many there are.

## A card has two sides

A question needs its answer. Two lists, one with questions and one with answers, would work, until somebody adds a word to only one of them. It is better to keep together what belongs together. A `struct` is a type of your own, made of parts that have names:

<!-- file cards.tempra -->
```tempra
import std.console;

/// One thing to learn.
struct Card
{
    string question;
    string answer;
}

void main()
{
    val cards =
        [
            Card { question = "Hund", answer = "dog" },
            Card { question = "Katze", answer = "cat" },
            Card { question = "Vogel", answer = "bird" },
        ];
    var right = 0;
    for (card in cards)
    {
        console.print("{card.question}: ");
        val answer = console.readLine() ?? return;
        if (answer.trim().equalsIgnoringCase(card.answer))
        {
            right += 1;
        }
        else
        {
            console.printLine("No, it is '{card.answer}'.");
        }
    }
    console.printLine("You knew {right} of {cards.length}.");
}
```

<!-- typed: dog | horse | Bird -->
```console
$ tempra run cards.tempra
Hund: dog
Katze: horse
No, it is 'cat'.
Vogel: Bird
You knew 2 of 3.
```

`string question;` in a struct is a *field*. `Card { question = "Hund", answer = "dog" }` makes a card, and `card.answer` reads one of its fields. If you forget a field, the compiler tells you.

There is one new word: `var right = 0;`. A `val` stays what it is. The number of right answers has to grow, so it is a `var`. `right += 1` adds 1 to it. If you write `val` there, the compiler complains at the line with `+=`. Try it.

`equalsIgnoringCase` compares two texts, and treats `Bird` and `bird` as equal. Nobody should fail because of a capital letter.

## Cards from a file

Words do not belong into the program. Put them into a file `animals.txt`, one card on each line:

<!-- file animals.txt -->
```text
Hund = dog
Katze = cat
Vogel = bird

Schildkröte = turtle
```

A function turns such a file into cards:

<!-- add cards.tempra after: struct Card -->
```tempra
import std.files;

/// Reads the cards of a file. Each line looks like "question = answer".
files.FileError!List<Card> readCards(str path)
{
    val text = try files.readText(path);
    var cards = List<Card>();
    for (line in text.lines())
    {
        val sides = line.cut("=") ?? continue;
        cards.add(Card { question = string(sides.before.trim()), answer = string(sides.after.trim()) });
    }
    return cards;
}
```

This function shows how most Tempra code looks, so here is each part of it.

**The first line** reads: `readCards` takes the path of a file, and gives a `List<Card>`, or a `FileError`. A `List` is a row that can grow, and what stands in `<` and `>` is the type of its items. A `!` in a type means that it can fail.

**`try`** is new. Reading a file can fail, because it may not be there. In the first tutorial you used `catch` to deal with an error on the spot. But this function does not know what to do about a missing file. That is for the one who called it to decide. `try` says: if this fails, leave the function, and pass the error on. Otherwise, go on with the text.

**`line.cut("=")`** cuts a line in two at the first `=`. If there is none, as in the empty line, the result is nothing, and `?? continue` goes on with the next line.

**`string(...)`** makes a copy. `sides.before` is not a text of its own. It only points to a part of the file's text, which goes away at the end of the function. A card that is kept needs its own copy. If you leave out the `string(...)`, the compiler refuses the program. [The fourth tutorial](04-read-a-server-log.md) is all about this, and why it is good.

Now use it in `main`:

<!-- replace cards.tempra: void main() -->
```tempra
!void main()
{
    val cards = try readCards("animals.txt");
    var right = 0;
    for (card in cards)
    {
        if (ask(card))
        {
            right += 1;
        }
    }
    console.printLine("You knew {right} of {cards.length}.");
}
```

`main` has a `!` in front now, because it can fail as well. If it does, the program prints the error and ends.

The part that asks about one card has become a function of its own, so that `main` stays easy to read. `bool` is the type of `true` and `false`:

<!-- add cards.tempra after: files.FileError!List<Card> readCards( -->
```tempra
/// Asks about one card. Returns whether the answer was right.
bool ask(Card card)
{
    console.print("{card.question}: ");
    val answer = console.readLine() ?? return false;
    if (answer.trim().equalsIgnoringCase(card.answer))
    {
        return true;
    }
    console.printLine("No, it is '{card.answer}'.");
    return false;
}
```

<!-- typed: dog | cat | bird | tortoise -->
```console
$ tempra run cards.tempra
Hund: dog
Katze: cat
Vogel: bird
Schildkröte: tortoise
No, it is 'turtle'.
You knew 3 of 4.
```

## Again, until you know them all

The point of cards is that the wrong ones come back. So we do not go through the list once. We take the first card off the stack. If the answer was wrong, it goes to the bottom. We are done when the stack is empty:

<!-- replace cards.tempra: !void main() -->
```tempra
!void main()
{
    var stack = try readCards("animals.txt");
    val count = stack.length;
    var tries = 0;
    while (!stack.isEmpty)
    {
        val card = stack.removeAt(0);
        tries += 1;
        if (!ask(card))
        {
            stack.add(card);
        }
    }
    console.printLine("You know all {count} cards now. It took {tries} tries.");
}
```

<!-- typed: dog | cat | bear | turtle | bird -->
```console
$ tempra run cards.tempra
Hund: dog
Katze: cat
Vogel: bear
No, it is 'bird'.
Schildkröte: turtle
Vogel: bird
You know all 4 cards now. It took 5 tries.
```

`!` in front of a `bool` means *not*. So the loop runs *while the stack is not empty*, and the card goes back *if the answer was not right*.

`stack.removeAt(0)` takes the first card out of the list and gives it to you. A card is in one place at a time, like a real one: first in the stack, then in your hand, which is `card`, and with `stack.add(card)` it is in the stack again. After that line, your hand is empty. If you use `card` once more, the compiler says so:

<!-- once replace cards.tempra: stack.add(card); -->
```tempra
            stack.add(card);
            console.printLine("'{card.question}' comes again.");
```
```console
$ tempra check cards.tempra
cards.tempra:49:34: error: 'card' was moved in line 48. [moved-value]
  48 |             stack.add(card);
     |             --------------- 'card' is moved here.
  49 |             console.printLine("'{card.question}' comes again.");
     |                                  ^^^^^^^^^^^^^
     = note: A value has one owner. Assigning it, returning it or passing it to an 'own' parameter moves it.
     = help: Make a copy there, or borrow it with '&'.
1 error. Run 'tempra explain moved-value' to learn more.
```

This is called *ownership*, and it is why Tempra programs neither leak memory nor use something that is gone. The solution here is to swap the two lines.

If somebody ends the input with Ctrl+D, or Ctrl+Z on Windows, `ask` returns `false` forever, and the loop never ends. That is a bug. Let `ask` tell apart three cases instead of two. A type with a few possible values is an `enum`:

<!-- add cards.tempra after: struct Card -->
```tempra
enum Answer
{
    Right,
    Wrong,
    None, // There is no more input.
}
```

<!-- replace cards.tempra: bool ask( -->
```tempra
/// Asks about one card.
Answer ask(Card card)
{
    console.print("{card.question}: ");
    val answer = console.readLine() ?? return .None;
    if (answer.trim().equalsIgnoringCase(card.answer))
    {
        return .Right;
    }
    console.printLine("No, it is '{card.answer}'.");
    return .Wrong;
}
```

The full name is `Answer.Wrong`. Where the compiler knows the type already, `.Wrong` is enough.

## Shuffle, and choose a file

Two more things make this a program that you will want to use. The cards should come in another order each time, and there should be more than one file. What stands behind the name of a program when it is started comes to `main` as `arguments`:

<!-- replace cards.tempra: !void main() -->
```tempra
import std.random;

void main([]string arguments)
{
    if (arguments.length != 1)
    {
        console.printErrorLine("Say which cards you want to learn, such as: cards animals.txt");
        return;
    }
    val path = arguments[0].view();
    var stack = readCards(path) catch (error)
    {
        console.printErrorLine("Cannot read '{path}': {error}.");
        return;
    };
    val count = stack.length;
    var random = random.Random();
    random.shuffle(var stack);

    var tries = 0;
    while (!stack.isEmpty)
    {
        val card = stack.removeAt(0);
        tries += 1;
        switch (ask(card))
        {
            .Right => {}
            .Wrong => stack.add(card),
            .None =>
            {
                console.printLine("\nThere are {stack.length + 1} cards left. See you soon!");
                return;
            }
        }
    }
    console.printLine("You know all {count} cards now. It took {tries} tries.");
}
```

<!-- not checked -->
```console
$ tempra run cards.tempra animals.txt
Vogel: bird
Hund: dog
Schildkröte: turtle
Katze: cat
You know all 4 cards now. It took 4 tries.
```

Your cards come in another order, of course. Without a file, or with a wrong one, the program says what to do:

```console
$ tempra run cards.tempra
Say which cards you want to learn, such as: cards animals.txt
$ tempra run cards.tempra plants.txt
Cannot read 'plants.txt': it does not exist.
```

- `[]string arguments` is a row of texts. Positions begin with 0, so `arguments[0]` is the first one.
- `catch (error)` gives the error a name this time, and `{error}` says in words what went wrong.
- `random.shuffle(var stack)` changes the list. The `var` shows that at the call. Whenever you read a call without `var`, you can be sure that it leaves your values as they are.
- `switch` picks the case that fits. The compiler makes sure that every case is there. If you add a fourth value to `Answer`, it shows you this place.

## What you know now

| Written | Meaning |
|---|---|
| `[a, b, c]`, `List<Card>` | Values in a row, and a row that can grow |
| `for (x in list)` | Do something with each |
| `struct`, `enum` | Types of your own: parts that belong together, and a choice of a few values |
| `var` | A name whose value can change |
| `E!T`, `try` | A function that can fail, and passing the error on |
| `switch` | One case for each value |
| `void main([]string arguments)` | What the user wrote behind the name of the program |

The whole program is in [`finished/02-flash-cards`](finished/02-flash-cards/cards.tempra).

## Go on by yourself

1. Accept several answers for one card, as in `Schildkröte = turtle, tortoise`. `split(",")` gives the parts of a text for a loop.
2. Let `cards animals.txt --backwards` ask for the German word.
3. Take only ten cards at a time from a large file. Look for a method of [`List`](../library/core.collections.md#list) that shortens it.

**Next:** [3. Keep track of your money](03-expenses.md), the first program with more than one file.
