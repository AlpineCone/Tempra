# 9. A preview in the browser

In [the fifth tutorial](05-make-a-website.md) you wrote a program that turns Markdown into HTML. It would be good to see the result while you type. So in this tutorial, the same code runs inside of a web page: on the left you write, and on the right you see the page.

![A page with Markdown on the left and the finished text on the right](pictures/preview.png)

There is no server that does the work. The browser runs your Tempra code itself, and it needs less than 50 KB.

**You learn:** building for the web, calling JavaScript and being called by it, a little `unsafe` code, and how to keep it small.

**You need:** `source/markdown.tempra` from the fifth tutorial, and a bit of HTML and JavaScript.

## A program for the web

Browsers can run WebAssembly, a kind of machine code that is the same on every computer. Tempra builds it like a program for any other system. Make a project:

```console
$ tempra new preview
Made 'preview'. Go there and use 'tempra run'.
$ cd preview
```

Copy `markdown.tempra` from the fifth tutorial into its folder `source`, or take [the finished one](finished/05-make-a-website/sitemaker/source/markdown.tempra). Not a single line in it has to change.

<!-- copy 05-make-a-website/sitemaker/source/markdown.tempra to preview/source/markdown.tempra -->

Then say in `project.tempra` that this project is for the web, and that it has a file in JavaScript:

<!-- file preview/project.tempra -->
```tempra
Project project = Project
{
    name = "preview",
    targets = ["web"],
    files = ["page.js"],
};
```

## Two sides

WebAssembly cannot touch the page. It has its own memory, and it can calculate, but it knows nothing of buttons and texts. JavaScript knows all of that. So such a program has two sides, and the first thing to do is to decide what they say to each other. We need little:

- The program asks for what is in the input.
- The program shows some HTML.
- The page tells the program when somebody types.

On the side of Tempra, that is a list of functions that somebody else has. `extern "C"` means that they are not written in Tempra, and are called in the way of C, which all languages know:

<!-- file preview/source/main.tempra -->
```tempra
import markdown;

extern "C"
{
    /// How many bytes the input has.
    usize inputSize();
    /// Copies the input into memory that belongs to the program.
    void readInput(raw *var char8 place, usize size);
    void showHtml(raw *char8 text, usize length);
    void whenTyped(raw void() callback);
}

/// What is in the input of the page.
own []char8 input()
{
    val size = unsafe inputSize();
    var own []char8 text = new ['\0'; size];
    unsafe readInput((&var text[..]).pointer, size);
    return text;
}

void update()
{
    val html = markdown.toHtml(input());
    unsafe showHtml(html[..].pointer, html.length);
}

void main()
{
    unsafe whenTyped(update);
    update();
}
```

There are some words in it that you have not needed until now.

**`raw *char8`** is a pointer as in C: only an address. The compiler does not know who owns what is there, or whether it still exists. JavaScript cannot promise anything about that either.

**`unsafe`** stands in front of each call to the other side. It says: the compiler cannot check this, but I have. So think about it for a moment. What does `readInput` need? Memory for `size` bytes, which must not end before the function is done. `text` has exactly that, and it lives until the end of `input`. So the call is right.

**`input`** is a safe function around unsafe calls. Nobody who uses it needs to know about any of this, or has to write `unsafe`. That is the way to do it everywhere: a few small functions with `unsafe` in them that you can check by reading, and a large program that has none.

## The page

The other side goes into `page.js`, next to `project.tempra`:

<!-- file preview/page.js -->
```js
// What the program can ask of the page.
export default (web) => {
  document.body.innerHTML = `
    <style>
      body { display: grid; grid-template-columns: 1fr 1fr; background: white; color: black; font: 18px/1.6 sans-serif; }
      textarea { border: 0; padding: 1em; background: #eee; color: black; font: 16px/1.6 monospace; resize: none; }
      main { padding: 0 1em; overflow-y: auto; }
    </style>
    <textarea spellcheck="false"># Hello

Write *something* here.</textarea>
    <main></main>`;
  const input = document.querySelector("textarea");
  const output = document.querySelector("main");
  const encoder = new TextEncoder();
  return {
    inputSize: () => encoder.encode(input.value).length,
    readInput: (place, size) => web.putText(input.value, place, size),
    showHtml(text, length) {
      output.innerHTML = web.text(text, length);
    },
    whenTyped(callback) {
      web.stayAlive(); // The program goes on after main.
      input.addEventListener("input", () => web.call(callback));
    },
  };
};
```

The file exports one function. It gets an object `web`, which knows how to reach into the memory of the program, and gives back the functions that are in the `extern "C"` block:

- `web.text(address, length)` reads a text out of the memory of the program.
- `web.putText(text, address, size)` writes one into it.
- `web.call(callback)` calls a function of the program, which here is `update`.
- `web.stayAlive()` says that the program is not over when `main` ends. A page has no loop that waits for the user, as `readLine` does in the terminal. The browser calls when something happens, and in between it draws the page.

If you forget a function, or misspell its name, the compiler tells you. It compares both files.

## Build and look

```console
$ tempra build -Oz --strip
…
built build/web/Oz/preview.js
```

`-Oz` makes the program as small as possible, because everybody who opens the page has to load it. `--strip` leaves out the names of the functions. The very first build for the web takes a little longer.

In `build/web/Oz` there is `preview.html`, with everything that it needs next to it. Browsers load such programs only from a server. Any will do, for example the one of Python:

<!-- not checked -->
```console
$ cd build/web/Oz
$ python3 -m http.server
Serving HTTP on 0.0.0.0 port 8000 (http://0.0.0.0:8000/) ...
```

Open `http://localhost:8000/preview.html`, and type. Every letter that you write goes to Tempra, which reads the whole text, makes blocks and then HTML out of it, and sends that back. It is so fast that you do not notice it.

Is it safe to put HTML into a page like that? For your own text, yes. `markdown.tempra` replaces every `<`, so no text can become a tag. But a link can begin with `javascript:`, and then it runs code when somebody clicks on it. Before you show what *others* have written, refuse such links.

## Remember the text

If you close the page, the text is gone. Browsers have a place for such things, `localStorage`. That is only a matter of the page, so only `page.js` changes. Add a line in front of `const encoder`, and one in `whenTyped`:

<!-- not checked -->
```js
  input.value = localStorage.getItem("text") ?? input.value;
```

<!-- not checked -->
```js
      input.addEventListener("input", () => {
        localStorage.setItem("text", input.value);
        web.call(callback);
      });
```

This shows why it was good to decide first what the two sides say to each other. Each of them can change without the other one.

## What you know now

- **`targets = ["web"]`** builds for the browser, and most code runs there as it is. Your Markdown is the proof.
- **`extern "C"`** names functions of others. For the web, they are written in JavaScript.
- **`unsafe`** marks what the compiler cannot check. Keep it in small functions with a safe outside.
- **In a browser, nothing waits.** `main` prepares everything, and then the page calls.

The whole project is in [`finished/09-preview-in-the-browser`](finished/09-preview-in-the-browser/preview). The [reference](../reference.md#programs-for-the-web) has everything that `web` can do.

## Go on by yourself

1. Add a button that saves the HTML as a file. It needs one more function, and no change in `markdown.tempra`.
2. Show the number of words under the text. Count them in Tempra: `words()` helps.
3. Let [the spreadsheet](06-spreadsheet.md) run in the browser, with the CSV on the left and the table on the right. Which parts of it can you take as they are?

**Next:** [10. Write a game](10-write-a-game.md), with a window, sixty pictures in a second, and a library in C.
