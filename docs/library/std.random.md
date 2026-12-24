# std.random

Numbers that nobody can guess easily. They are good for games, tests and simulations, and
not for passwords or keys.

```tempra
import std.console;
import std.random;

void main()
{
    var random = random.Random(7);
    var cards = ["ace", "king", "queen"];
    random.shuffle(var cards);
    val dice = random.between(1, 6);
    console.printLine("{dice >= 1 && dice <= 6} {cards.contains("king")}");
}
```
```text
true true
```

With a number in the parentheses, as here, every run of the program gets the same values.
Without one, every run gets others.

### Random

```tempra declaration
struct Random
```

Gives numbers one after the other. This is xoshiro256++ by Blackman and Vigna.

    var random = Random();
    val dice = random.between(1, 6);
    random.shuffle(&var cards[..]);

- `this()`

  Starts anywhere, so every run of the program gets other numbers.

- `this(uint64 seed)`

  Always gives the same numbers for the same seed.

- `uint64 next() var`

  Any of all the numbers with 64 bits.

- `I between<I : Integer>(I lowest, I highest) var`

  Any whole number from `lowest` to `highest`, both included.

- `float64 fraction() var`

  Any number from 0.0 up to 1.0, which is not included.

- `bool chance(float64 likelihood) var`

  True with this likelihood, from 0.0 for never to 1.0 for always.

- `void shuffle<T>([]var T items) var`

  Puts the items in any order.

- `?*T pick<T>([]T items) var from items`

  One of the items, or null if there are none.
