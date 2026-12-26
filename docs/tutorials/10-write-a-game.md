# 10. Write a game

![A game with rows of colored bricks, a ball and a paddle](pictures/bricks.png)

A ball, a paddle, and fifty bricks that have to go. It is one of the oldest games, and it has everything that larger ones have: a picture sixty times in a second, keys, rules, and screens that follow each other. For the window you use SDL, a library in C that is inside of thousands of games.

**You learn:** packages, libraries in C with a safe type around them, constructors that can fail, classes, and how a game keeps its time.

**You need:** [the fifth tutorial](05-make-a-website.md). [The ninth](09-preview-in-the-browser.md) has explained `unsafe`.

## The rules come first

A game is easier to write if its rules know nothing about windows and keys. Then you can test them, and change the way it looks without breaking them.

```console
$ tempra new bricks
made 'bricks'; go there and use 'tempra run'
$ cd bricks
```

The ball, the paddle and the bricks are boxes on a field, which is 800 wide and 600 high. Make `source/game.tempra`:

<!-- file bricks/source/game.tempra -->
```tempra
// The rules of the game. Nothing in here knows about windows or keys.

/// The size of the field.
public val width = 800.0;
public val height = 600.0;

public struct Box
{
    public float64 x;
    public float64 y;
    public float64 width;
    public float64 height;

    public bool touches(Box other)
    {
        return x < other.x + other.width && other.x < x + width && y < other.y + other.height && other.y < y + height;
    }
}

public struct Brick
{
    public Box box;
    public int32 row;
}

public enum Outcome
{
    Playing,
    Won,
    Lost,
}

/// Where the player wants the paddle to go.
public enum Direction
{
    None,
    Left,
    Right,
}

public struct Game
{
    public Box paddle = Box { x = 340, y = 560, width = 120, height = 14 };
    public Box ball = Box { x = 394, y = 400, width = 12, height = 12 };
    public List<Brick> bricks = [];
    public int32 score = 0;
    public int32 lives = 3;
    float64 speedX = 160;
    float64 speedY = -280;

    public this()
    {
        for (row in 0..5)
        {
            for (column in 0..10)
            {
                val x = 25 + cast<float64>(column) * 75;
                val y = 60 + cast<float64>(row) * 28;
                bricks.add(Brick { box = Box { x = x, y = y, width = 70, height = 22 }, row = row });
            }
        }
    }

    public Outcome outcome => if (bricks.isEmpty) .Won else if (lives == 0) .Lost else .Playing;

    /// Lets some time go by.
    public void advance(float64 seconds, Direction direction) var
    {
        movePaddle(seconds, direction);
        ball.x += speedX * seconds;
        ball.y += speedY * seconds;
        bounceFromWalls();
        bounceFromPaddle();
        hitBrick();
    }

    void movePaddle(float64 seconds, Direction direction) var
    {
        val step = switch (direction)
        {
            .None => 0.0,
            .Left => -600 * seconds,
            .Right => 600 * seconds,
        };
        paddle.x = (paddle.x + step).clamp(0, width - paddle.width);
    }

    void bounceFromWalls() var
    {
        if (ball.x < 0)
        {
            speedX = speedX.abs();
        }
        else if (ball.x + ball.width > width)
        {
            speedX = -speedX.abs();
        }
        if (ball.y < 0)
        {
            speedY = speedY.abs();
        }
        else if (ball.y > height)
        {
            lives -= 1;
            ball = Box { x = 394, y = 400, width = 12, height = 12 };
            speedX = 160;
            speedY = -280;
        }
    }

    void bounceFromPaddle() var
    {
        if (speedY > 0 && ball.touches(paddle))
        {
            speedY = -speedY;
            // The farther out it hits, the more it goes to the side.
            val distance = (ball.x + ball.width / 2) - (paddle.x + paddle.width / 2);
            speedX = distance * 6;
        }
    }

    void hitBrick() var
    {
        val hit = bricks.findWhere((brick) => brick.box.touches(ball)) ?? return;
        val brick = bricks.removeAt(hit);
        score += (5 - brick.row) * 10;
        speedY = -speedY * 1.01;
    }
}
```

It is long, but there is nothing in it that you do not know. A few remarks:

- `advance` is the heart of it. It lets a little time go by, and moves everything by *speed times seconds*. That works for any number of pictures in a second.
- `outcome` is a computed value. Nobody can forget to update it, because it is worked out from the bricks and lives each time.
- `clamp` keeps a number between two others, so the paddle stays on the field.
- `speedX.abs()` is the speed to the right, whatever it was before. `speedX = -speedX` would be a trap. If the ball is still behind the wall in the next step, it would turn around again, and stick to the wall.
- Where the ball hits the paddle decides where it goes. Without that, the player could not aim, and there would be no game.

### Let a robot play

How do you test a game? You could look at each rule. Or you let somebody play who never gets tired:

<!-- add bricks/source/game.tempra -->
```tempra
test "a robot can win"
{
    var game = Game();
    for (i in 0..200_000)
    {
        // It aims at another part of the paddle all the time, so that the ball goes everywhere.
        val aim = cast<float64>(i / 100 % 9) * 10 - 40;
        val distance = game.ball.x - (game.paddle.x + 54 + aim);
        game.advance(0.005, if (distance < -5) .Left else if (distance > 5) .Right else .None);
        if (game.outcome != .Playing)
        {
            break;
        }
    }
    expect(game.outcome == .Won);
    expect(game.score == 1500);
}
```
```console
$ tempra test source/game.tempra
1 test, 0 failed
```

This robot plays 1,000 seconds of the game at most, and that takes a blink. Winning needs everything: the walls, the paddle, the bricks and the score. If you make the ball faster one day, you will know whether the game can still be won.

## A window from C

Now add SDL to the project:

<!-- large -->
```console
$ tempra add sdl
added 'sdl' … to 'libraries/sdl'
```

The command has copied the source code of SDL into `libraries/sdl`, and has written into `project.tempra` that you use it, and which version. There is nothing to install, neither for you nor for the players.

SDL is written in C. You import its header, and all its functions are there. But C has rules that are only in its documentation: call `SDL_Init` first, destroy the renderer before the window, call `SDL_Quit` at the end, and look at each result. We put all of that into one type, and then nobody has to think about it again. This is `source/window.tempra`:

<!-- file bricks/source/window.tempra -->
```tempra
unsafe import c "SDL3/SDL.h" as sdl;
import std.system;

public enum WindowError : Formattable
{
    NotPossible(string reason),

    public void format(*var TextWriter writer, FormatOptions options)
    {
        switch (this)
        {
            .NotPossible(reason) => writer.writeText(reason),
        }
    }
}

/// The error that SDL has noticed last.
WindowError lastError()
{
    val reason = sdl.SDL_GetError() ?? return .NotPossible("nobody knows why");
    return .NotPossible(string(unsafe system.textFromC(reason)));
}

/// A window to draw in. It closes when it ends.
public struct Window
{
    raw *var sdl.SDL_Window window;
    raw *var sdl.SDL_Renderer renderer;

    public WindowError!this(str title, int32 width, int32 height)
    {
        if (!sdl.SDL_Init(sdl.SDL_INIT_VIDEO))
        {
            fail lastError();
        }
        errdefer sdl.SDL_Quit();
        val name = system.CText(title) catch (_) fail .NotPossible("the title has a zero in it");
        window = sdl.SDL_CreateWindow(name.pointer, width, height, 0) ?? fail lastError();
        errdefer sdl.SDL_DestroyWindow(window);
        renderer = sdl.SDL_CreateRenderer(window, null) ?? fail lastError();
        sdl.SDL_SetRenderVSync(renderer, 1);
    }

    ~this()
    {
        sdl.SDL_DestroyRenderer(renderer);
        sdl.SDL_DestroyWindow(window);
        sdl.SDL_Quit();
    }
}
```

**`unsafe import c`** says that we trust this header as a whole. Without `unsafe`, every single call would need the word.

**The constructor can fail**, because of the `WindowError!` in front of `this`. There may be no screen, for example. SDL gives a null pointer then, and `?? fail lastError()` turns that into an error with a reason.

**`errdefer`** cleans up if something fails later. If there is a window but no renderer, the window has to go again, and then SDL. The lines stand right behind what they undo, so it is easy to see that nothing is missing.

**`~this()`** is the destructor. It runs when the window ends, at the end of the block that it belongs to, on every way out. If you use a `Window`, you cannot forget to close it.

Drawing and reading the keys are methods. Add these two types in front of `Window`:

<!-- add bricks/source/window.tempra after: WindowError lastError() -->
```tempra
import game;

public struct Color
{
    public uint8 red;
    public uint8 green;
    public uint8 blue;
}
```

<!-- add bricks/source/window.tempra after: public struct Color -->
```tempra
/// What the player does right now.
public struct Input
{
    public game.Direction direction = .None;
    public bool isStarting = false;
}

/// Whether a key is held down.
bool isDown(sdl.SDL_Scancode key)
{
    val keys = sdl.SDL_GetKeyboardState(null) ?? return false;
    return unsafe *offset(keys, cast<usize>(key));
}
```

And these methods to `Window`, behind the destructor:

<!-- add bricks/source/window.tempra after: ~this() -->
```tempra
    /// Makes everything dark.
    public void clear() var
    {
        sdl.SDL_SetRenderDrawColor(renderer, 20, 24, 32, 255);
        sdl.SDL_RenderClear(renderer);
    }

    public void fill(game.Box box, Color color) var
    {
        val area = sdl.SDL_FRect
        {
            x = cast<float32>(box.x),
            y = cast<float32>(box.y),
            w = cast<float32>(box.width),
            h = cast<float32>(box.height),
        };
        sdl.SDL_SetRenderDrawColor(renderer, color.red, color.green, color.blue, 255);
        sdl.SDL_RenderFillRect(renderer, &area);
    }

    public void write(float32 x, float32 y, str text) var
    {
        val line = system.CText(text) catch (_) return;
        sdl.SDL_SetRenderDrawColor(renderer, 240, 240, 240, 255);
        // The letters are small, so everything is twice as large for a moment.
        sdl.SDL_SetRenderScale(renderer, 2, 2);
        sdl.SDL_RenderDebugText(renderer, x / 2, y / 2, line.pointer);
        sdl.SDL_SetRenderScale(renderer, 1, 1);
    }

    /// Shows what was drawn since the last time. This waits until the screen is ready for it.
    public void show() var
    {
        sdl.SDL_RenderPresent(renderer);
    }

    /// What the player does. Null if they want to leave.
    public ?Input readInput() var
    {
        var input = Input {};
        var event = unsafe uninitialized<sdl.SDL_Event>();
        while (sdl.SDL_PollEvent(&var event))
        {
            val kind = unsafe event.type;
            if (kind == sdl.SDL_EVENT_QUIT)
            {
                return null;
            }
            if (kind == sdl.SDL_EVENT_KEY_DOWN && unsafe event.key.key == sdl.SDLK_SPACE)
            {
                input.isStarting = true;
            }
        }
        if (isDown(sdl.SDL_SCANCODE_LEFT))
        {
            input.direction = .Left;
        }
        else if (isDown(sdl.SDL_SCANCODE_RIGHT))
        {
            input.direction = .Right;
        }
        return input;
    }
```

There are two kinds of keys here. For the space bar, it matters *when* it goes down, and SDL reports that as an event. For the arrows, it matters *whether* they are down right now, so we ask for the state of the keyboard.

`SDL_Event` is a `union` in C: the same bytes mean different things, depending on `type`. Nobody but us can know which one is right, so each look into it is `unsafe`. We ask for the type first, and that makes it correct.

## Screens

The game begins with a title. Then comes the game itself, and at the end the score. All of these are drawn, react to keys, and can lead to another screen. We could use an enum and a `switch`, or an interface. This time, we take a class, because the screens also share some code:

<!-- file bricks/source/screens.tempra -->
```tempra
import game;
import window;

/// One thing that the window can show.
public abstract class Screen
{
    float64 time = 0;

    /// Lets time go by. Returns the screen that comes next, or null to stay here.
    public abstract ?own *Screen update(float64 seconds, window.Input input) var;

    public abstract void draw(var window.Window window);

    protected void countTime(float64 seconds) var
    {
        time += seconds;
    }

    protected void drawHint(var window.Window window, str text)
    {
        if (time % 1 < 0.6)
        {
            window.write(280, 400, text);
        }
    }
}

public class TitleScreen : Screen
{
    public override ?own *Screen update(float64 seconds, window.Input input) var
    {
        countTime(seconds);
        if (input.isStarting)
        {
            return new PlayScreen();
        }
        return null;
    }

    public override void draw(var window.Window window)
    {
        window.write(352, 240, "BRICKS");
        drawHint(var window, "Press space");
    }
}
```

- An **`abstract class`** describes what its kinds have in common. There are no objects of `Screen` itself. `update` and `draw` have no body here, so every kind of screen has to have its own.
- **`class TitleScreen : Screen`** is one of the kinds. `override` says that a method takes the place of one in `Screen`. If you misspell its name, the compiler tells you.
- **`protected`** opens something to the kinds, and to nobody else. `time` has no such word, so only this file can use it.

`update` gives back the next screen, and nothing if this one stays. That little idea keeps the order of the screens in one place each, and the main loop does not have to know any of them.

Now the other two:

<!-- add bricks/source/screens.tempra -->
```tempra
class PlayScreen : Screen
{
    game.Game game;

    public this()
    {
        game = game.Game();
    }

    public override ?own *Screen update(float64 seconds, window.Input input) var
    {
        game.advance(seconds, input.direction);
        switch (game.outcome)
        {
            .Playing => return null,
            .Won => return new EndScreen("You did it!", game.score),
            .Lost => return new EndScreen("Game over", game.score),
        }
    }

    public override void draw(var window.Window window)
    {
        for (brick in game.bricks)
        {
            window.fill(brick.box, rowColors[cast<usize>(brick.row)]);
        }
        window.fill(game.paddle, white);
        window.fill(game.ball, white);
        window.write(20, 16, "{game.score}");
        window.write(660, 16, "Lives {game.lives}");
    }
}

val white = window.Color { red = 240, green = 240, blue = 240 };
val rowColors =
    [
        window.Color { red = 229, green = 80, blue = 80 }, window.Color { red = 229, green = 143, blue = 75 },
        window.Color { red = 217, green = 192, blue = 90 }, window.Color { red = 110, green = 190, blue = 120 },
        window.Color { red = 90, green = 150, blue = 230 },
    ];
```

<!-- add bricks/source/screens.tempra -->
```tempra
class EndScreen : Screen
{
    string message;
    int32 score;

    public this(str message, int32 score)
    {
        this.message = string(message);
        this.score = score;
    }

    public override ?own *Screen update(float64 seconds, window.Input input) var
    {
        countTime(seconds);
        if (input.isStarting)
        {
            return new PlayScreen();
        }
        return null;
    }

    public override void draw(var window.Window window)
    {
        window.write(312, 220, message);
        window.write(312, 260, "{score} points");
        drawHint(var window, "Press space");
    }
}
```

`PlayScreen` is short, because the rules are elsewhere. It passes the keys on, and draws what is there.

When do you take a class, and when a struct? Nine tutorials have managed without a class. A struct is a value: a color, a brick, a whole game. A class is for things that are *one of several kinds*, live at one place, and are used through a pointer. If you are not sure, begin with a struct.

## The loop

<!-- file bricks/source/main.tempra -->
```tempra
import screens;
import std.console;
import std.time;
import window;

/// The game goes on in steps of this length, no matter how fast the computer is.
val step = 1.0 / 240;

int32 main()
{
    var window = window.Window("Bricks", 800, 600) catch (error)
    {
        console.printErrorLine("There is no window: {error}.");
        return 1;
    };
    var own *screens.Screen screen = new screens.TitleScreen();
    var watch = time.Stopwatch();
    var waiting = 0.0; // The time that has gone by, and is not in the game yet.
    while (true)
    {
        val input = window.readInput() ?? return 0;
        waiting += min(watch.restart().inSeconds(), 0.1);
        while (waiting >= step)
        {
            waiting -= step;
            val next = screen.update(step, input);
            if (next != null)
            {
                screen = next;
            }
        }
        window.clear();
        screen.draw(var window);
        window.show();
    }
}
```

<!-- large -->
```console
$ tempra check
```

<!-- not checked -->
```console
$ tempra run
```

The first build compiles all of SDL and takes a while. After that, only your own code is compiled again. Press space, and use the arrow keys.

Each round of the loop does four things: read the keys, let time go by, draw, show. `window.show()` waits for the screen, so there are as many rounds as the screen has pictures in a second.

The interesting part is `waiting`. The simplest way would be `screen.update(watch.restart().inSeconds(), input)`. But then the game would be different on each computer. If one picture takes long, the ball makes a large jump, and can jump over a brick. So the time goes into a purse, `waiting`, and the game takes it out in small steps that are always the same. On every computer, the ball flies the same way, and the robot was right.

`min(…, 0.1)` is for the case that somebody moves the window, and the program stands still for a while. The game should not catch up on all of that at once.

## Give it to others

<!-- not checked -->
```console
$ tempra build -O3 --strip
built build/O3/bricks
$ tempra build -O3 --strip --target x64-windows
built build/x64-windows/O3/bricks.exe
```

Each of these is one file, without any libraries next to it. You can build for Windows on a Mac, and the other way around. On Windows, a black console opens behind the window. `hasConsole = false` in the `Output` of your project takes it away.

## What you know now

- **Rules without a window** can be tested, even by a robot.
- **`tempra add`** gets a package, and `import c` reads the header of a library in C.
- **A type around it** with a constructor, `errdefer` and a destructor turns the rules of a C library into something that nobody can get wrong.
- **An `abstract class`** is for things of several kinds that share code.
- **Small, equal steps** make a game the same on all computers.

The whole project is in [`finished/10-write-a-game`](finished/10-write-a-game/bricks). It does not contain SDL, so use `tempra add sdl` in its folder first.

## Go on by yourself

1. Write levels as text, with a letter for each brick, and let a new one follow when a level is done.
2. Some bricks need two hits. Which type has to change, and how can the player see it?
3. Make sounds. SDL can play them, and the page of the package tells you what is in it. Begin with a method `beep` of `Window`.
4. Keep the best score in a file, as [the expenses](03-expenses.md#save-it) do.
5. Let it run in a browser. [The page of the package](https://github.com/AlpineCone/TempraPackages/tree/main/sdl#in-browsers) says what is different there.

## Where to go from here

You have written ten programs, and used nearly everything that Tempra has. The best next step is a program that *you* need. When you miss something:

- The [reference](../reference.md) has every rule of the language, with examples.
- The [standard library](../library/README.md) has more than these tutorials used: dates, processes, random numbers, checksums, encodings.
- The [editor](https://github.com/AlpineCone/Tempra/tree/main/ide) is a large program in Tempra, and its code is there to read. It uses SDL as well, in the same way as your game.
