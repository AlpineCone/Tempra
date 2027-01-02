# 4. Read a server log

A web server writes a line for every page that somebody asks for. After a few weeks that is a file with millions of lines, and the answers are in there: Which pages do people like? Which links are broken? In this tutorial you write a program that finds out, and goes through a million lines in less than a second.

On the way you learn the one thing that makes Tempra different from most languages: who owns a value, and who only looks at it. It is the reason why this program needs so little memory, and why it never reads something that is gone.

**You learn:** owning and borrowing, `string` and `str`, `ref struct`, measuring, and interfaces.

**You need:** [the third tutorial](03-expenses.md), or the first half of the [guide](../guide.md).

## The log

Make a project:

```console
$ tempra new weblog
Made 'weblog'. Go there and use 'tempra run'.
$ cd weblog
```

And put this file `small.log` into its folder:

<!-- file weblog/small.log -->
```text
203.0.113.7 - - [24/Dec/2026:09:12:01 +0000] "GET /index.html HTTP/1.1" 200 5120
203.0.113.7 - - [24/Dec/2026:09:12:02 +0000] "GET /style.css HTTP/1.1" 200 1840
198.51.100.23 - - [24/Dec/2026:09:12:40 +0000] "GET /index.html HTTP/1.1" 200 5120
198.51.100.23 - - [24/Dec/2026:09:13:05 +0000] "GET /shoes.html HTTP/1.1" 404 312
192.0.2.99 - - [24/Dec/2026:09:14:11 +0000] "GET /index.html HTTP/1.1" 200 5120
this line is broken
192.0.2.99 - - [24/Dec/2026:09:14:30 +0000] "POST /order HTTP/1.1" 500 98
192.0.2.99 - - [24/Dec/2026:09:14:41 +0000] "GET /shoes.html HTTP/1.1" 404 312
```

Most servers write in this form. First comes the address of the visitor, then the time, then what was asked for in quotes. The number after that says how it went: 200 is good, 404 means that there is no such page, and from 500 on the server itself had a problem. Last is the size of the answer.

## Take a line apart

A module `source/requests.tempra` turns a line into its parts:

<!-- file weblog/source/requests.tempra -->
```tempra
/// One line of the log.
public struct Request
{
    public string address;
    public string method;
    public string path;
    public int32 status;
    public int64 size;
}

/// Reads a line. Null if it does not look like one of a log.
public ?Request parseLine(str line)
{
    val start = line.cut("\"") ?? return null;
    val rest = start.after.cut("\"") ?? return null;
    val address = start.before.cut(" ") ?? return null;
    var asked = rest.before.words();
    var numbers = rest.after.words();
    val method = asked.next() ?? return null;
    val path = asked.next() ?? return null;
    val status = numbers.next() ?? return null;
    val size = numbers.next() ?? return null;
    return Request
    {
        address = string(address.before),
        method = string(method),
        path = string(path),
        status = status.parse<int32>() catch (_) return null,
        size = size.parse<int64>() catch (_) 0, // Some servers write "-" for nothing.
    };
}

test "a good line"
{
    val line = "192.0.2.1 - - [24/Dec/2026:09:12:01 +0000] \"GET /a.html HTTP/1.1\" 200 5120";
    val request = parseLine(line) ?? panic("this line is good");
    expect(request.address == "192.0.2.1");
    expect(request.method == "GET");
    expect(request.path == "/a.html");
    expect(request.status == 200);
    expect(request.size == 5120);
}

test "bad lines"
{
    expect(parseLine("") == null);
    expect(parseLine("this line is broken") == null);
    expect(parseLine("1.2.3.4 \"GET /\" many 5") == null);
}
```

`cut` cuts a text at the first quote, and `after` is what follows. Inside of a text in quotes, a quote is written as `\"`. `words()` gives the words one by one: each call of `next()` gives another one, and `null` when there are no more.

The function has many ways out, and all of them are written down. There is no line that makes it crash.

`main.tempra` reads all requests into a list, and then asks a first question. It also says how long that took:

<!-- file weblog/source/main.tempra -->
```tempra
import requests;
import std.console;
import std.files;
import std.time;

/// Reads all requests of a log. Lines that are broken are left out.
!List<requests.Request> readLog(str path)
{
    val text = try files.readText(path);
    var all = List<requests.Request>();
    for (line in text.lines())
    {
        all.add(requests.parseLine(line) ?? continue);
    }
    return all;
}

!void main([]string arguments)
{
    if (arguments.length != 1)
    {
        console.printErrorLine("Say which log to read, such as: weblog small.log");
        return;
    }
    val watch = time.Stopwatch();
    val all = try readLog(arguments[0]);
    var missing = 0;
    for (request in all)
    {
        if (request.status == 404)
        {
            missing += 1;
        }
    }
    console.printLine("{missing} of {all.length} requests found nothing, after {watch.elapsed():.1}");
}
```
```console
$ tempra test
2 tests, 0 failed
$ tempra run small.log
2 of 7 requests found nothing, after …
```

## A million lines

Whether a program is fast shows only with enough work. A second small program can write a large log. Save it as `source/make.tempra`:

<!-- file weblog/source/make.tempra -->
```tempra
import std.files;
import std.random;

/// Writes a log with a million lines.
!void main()
{
    val paths = ["/index.html", "/style.css", "/shoes.html", "/hats.html", "/order"];
    val statuses = [200, 200, 200, 200, 304, 404, 500];
    var random = random.Random(1);
    var log = files.FileWriter(try files.open("large.log", .Write));
    for (i in 0..1_000_000)
    {
        val path = *(random.pick(paths) ?? return);
        val status = *(random.pick(statuses) ?? return);
        log.write("10.0.{random.between(0, 9)}.{random.between(1, 254)} - - ");
        log.write("[24/Dec/2026:{i / 41_667:02}:{i / 695 % 60:02}:00 +0000] ");
        log.write("\"GET {path} HTTP/1.1\" {status} {random.between(100, 9999)}\n");
    }
    try log.finish();
}
```

`random.Random(1)` starts with the number 1, so it gives the same "random" numbers each time, and your log is the same as mine. `FileWriter` collects small pieces of text and writes them together, which is much faster than a million little writes.

Let the project build both programs. That goes into `project.tempra`:

<!-- file weblog/project.tempra -->
```tempra
Project project = Project
{
    name = "weblog",
    outputs = [Output { name = "weblog" }, Output { name = "make", source = "source/make.tempra" }],
};
```

`-O2` is for programs that have to be fast. The compiler takes longer, and the program runs several times as fast:

```console
$ tempra build -O2
built build/O2/weblog
built build/O2/make
$ ./build/O2/make
$ ./build/O2/weblog large.log
143306 of 1000000 requests found nothing, after …
```

On my computer, that takes 0.2 seconds. That is not bad. But look at the memory in the task manager, or with `top`: the log has 75 MB, and the program needs 205 MB for it. With a log of a few gigabytes, that is the end of it.

## Look, do not copy

Where does the memory go? Each request has three texts of its own. `string(address.before)` copies the address, and the others do the same. Those are three million copies of what is in memory already, because `text` has the whole file.

A `string` is a text that has its own memory. A `str` is only a view: it says where a text begins and how long it is, and the letters belong to somebody else. `line.cut` gives `str`, and so does `words`. They copy nothing. What if the request had those?

<!-- once replace weblog/source/requests.tempra: public struct Request -->
```tempra
/// One line of the log.
public struct Request
{
    public str address;
    public str method;
    public str path;
    public int32 status;
    public int64 size;
}
```
```console
$ tempra check
…error: 'Request' would keep a pointer to something that it does not own. [borrowed-field]
…
```

The compiler has a point. A struct can be stored anywhere and for as long as you like. If it only looks at a text, what happens when that text is gone? In C++, this is where a program reads memory that belongs to something else by now. It may work for years, and then print nonsense or crash.

But sometimes a view is just what you want. Then say so, and write `ref struct`. That is a struct that borrows, and the compiler watches that it never lives longer than what it looks at:

<!-- replace weblog/source/requests.tempra: public struct Request -->
```tempra
/// One line of the log. Its texts are parts of that line, and borrowed from it.
public ref struct Request
{
    public str address;
    public str method;
    public str path;
    public int32 status;
    public int64 size;
}
```

`parseLine` gets shorter, because there is nothing to copy:

<!-- replace weblog/source/requests.tempra: public ?Request parseLine( -->
```tempra
/// Reads a line. Null if it does not look like one of a log.
public ?Request parseLine(str line)
{
    val start = line.cut("\"") ?? return null;
    val rest = start.after.cut("\"") ?? return null;
    val address = start.before.cut(" ") ?? return null;
    var asked = rest.before.words();
    var numbers = rest.after.words();
    val method = asked.next() ?? return null;
    val path = asked.next() ?? return null;
    val status = numbers.next() ?? return null;
    val size = numbers.next() ?? return null;
    return Request
    {
        address = address.before,
        method = method,
        path = path,
        status = status.parse<int32>() catch (_) return null,
        size = size.parse<int64>() catch (_) 0, // Some servers write "-" for nothing.
    };
}
```
The list has to go, too. It would keep the requests after the text is gone, and a `List` can only have values that own everything. We do not need it: a request can be looked at right when it is read, and forgotten after that. So `readLog` disappears, and `main` has the loop:

<!-- file weblog/source/main.tempra -->
```tempra
import requests;
import std.console;
import std.files;
import std.time;

!void main([]string arguments)
{
    if (arguments.length != 1)
    {
        console.printErrorLine("Say which log to read, such as: weblog small.log");
        return;
    }
    val watch = time.Stopwatch();
    val text = try files.readText(arguments[0]);
    var count = 0;
    var missing = 0;
    for (line in text.lines())
    {
        val request = requests.parseLine(line) ?? continue;
        count += 1;
        if (request.status == 404)
        {
            missing += 1;
        }
    }
    console.printLine("{missing} of {count} requests found nothing, after {watch.elapsed():.1}");
}
```
```console
$ tempra test
2 tests, 0 failed
$ tempra build -O2
built build/O2/weblog
built build/O2/make
$ ./build/O2/weblog large.log
143306 of 1000000 requests found nothing, after …
```

Now it is 0.15 seconds, and 75 MB: the file, and nothing else.

### What the compiler watches

You may wonder what happens if you get this wrong. Try it: a function that cleans up a line and returns a part of it.

<!-- file weblog/source/wrong.tempra -->
```tempra
import requests;

?requests.Request parseMessy(str line)
{
    val clean = line.replace("\t", " ");
    return requests.parseLine(clean);
}

void main()
{
    _ = parseMessy("");
}
```
```console
$ tempra check source/wrong.tempra
source/wrong.tempra:6:31: error: The result would point to 'clean', which ends with the function. [dangling-pointer]
  6 |     return requests.parseLine(clean);
    |                               ^^^^^
    = note: A variable of a function is released when the function returns, so nothing can point to it afterwards.
    = help: Return the value itself instead of a pointer to it.
1 error. Run 'tempra explain dangling-pointer' to learn more.
```

`replace` makes a new text, and `clean` owns it. At the end of the function, `clean` ends, and its memory with it. The request would look at nothing. The compiler follows every view back to its owner, also through `parseLine` and into the struct. Delete the file `wrong.tempra` again. The right way would be to let the caller own the clean line.

<!-- delete weblog/source/wrong.tempra -->

So there are three ways to have a text, and you can choose by one question: *who needs it for how long?*

| Situation | Type |
|---|---|
| A function reads it | `str` as the parameter |
| A value looks at it for a while | a `ref struct` with a `str` |
| Somebody keeps it | `string` |

## Count the pages

A request goes away with each round of the loop, but the counts stay. So here we do need a `string`, one for each page and not one for each line. Make `source/reports.tempra`:

<!-- file weblog/source/reports.tempra -->
```tempra
import std.console;

/// Counts how often each text came.
struct Counter
{
    Map<string, int64> counts = Map<string, int64>();

    void add(str name) var
    {
        val count = counts.getVar(name);
        if (count != null)
        {
            *count += 1;
        }
        else
        {
            counts.set(string(name), 1);
        }
    }

    /// Prints the names that came most often.
    void printLargest(usize limit)
    {
        val names = counts.keys();
        val numbers = counts.values();
        var order = List<usize>();
        for (i in 0..counts.length)
        {
            order.add(i);
        }
        order.sortBy((a, b) => numbers[a] > numbers[b] || numbers[a] == numbers[b] && names[a] < names[b]);
        for (i in order[..min(limit, order.length)])
        {
            console.printLine("{numbers[i]:8}  {names[i]}");
        }
    }
}
```

In `add`, `counts.getVar(name)` gives a pointer to the count in the map, or `null` if this page is new. Only a new page gets a copy of its name. With five pages, that is five copies for a million lines.

`printLargest` needs the counts in another order, and does not copy the names for that either. `keys()` and `values()` look into the map, where the count of `names[i]` is `numbers[i]`. So it is enough to sort the positions.

There is one more rule, and it is the last one: while somebody looks at a value, nobody may change it. Think of `add` with its lines in another order:

<!-- once replace weblog/source/reports.tempra: void add(str name) var -->
```tempra
    void add(str name) var
    {
        val count = counts.getVar(name) ?? return;
        counts.set(string("total"), 0);
        *count += 1;
    }
```

```console
$ tempra check source/reports.tempra
source/reports.tempra:11:9: error: 'counts' cannot be changed here, because it is borrowed with 'var' in line 10. [borrow-conflict]
  10 |         val count = counts.getVar(name) ?? return;
     |                     ------------------- 'count' borrows it here.
  11 |         counts.set(string("total"), 0);
     |         ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
  12 |         *count += 1;
     |         ------------ 'count' is still used here.
     = note: While a pointer can change a value, nothing else can use the value.
     = help: Do this after the last use of 'count', or use a copy there.
1 error. Run 'tempra explain borrow-conflict' to learn more.
```

Setting a new key can move the whole map to a larger place in memory. `count` would point to where it was. The compiler sees that `count` is used after the change, and refuses. In the real `add`, only one of the two happens, and that is fine.

## Several reports

We want to know more than one thing: the pages that people like, the links that are broken, and how many visitors there were. Each of these looks at all requests, and prints something at the end. That is what they have in common, and an *interface* says it:

<!-- add weblog/source/reports.tempra -->
```tempra
import requests;

/// Something that looks at all requests, and has something to say at the end.
public interface Report
{
    void add(requests.Request request) var;

    void print();
}

public struct PopularPages : Report
{
    Counter pages = Counter {};

    public void add(requests.Request request) var
    {
        if (request.status < 400)
        {
            pages.add(request.path);
        }
    }

    public void print()
    {
        console.printLine("Popular pages");
        pages.printLargest(3);
    }
}

public struct Problems : Report
{
    Counter problems = Counter {};

    public void add(requests.Request request) var
    {
        if (request.status >= 400)
        {
            problems.add("{request.status} {request.path}");
        }
    }

    public void print()
    {
        console.printLine("Problems");
        problems.printLargest(10);
    }
}

public struct Visitors : Report
{
    Set<string> addresses = Set<string>();
    int64 size = 0;

    public void add(requests.Request request) var
    {
        size += request.size;
        if (!addresses.contains(request.address))
        {
            addresses.add(string(request.address));
        }
    }

    public void print()
    {
        console.printLine("{addresses.length} visitors got {cast<float64>(size) / 1_000_000:.2} MB");
    }
}
```

A type that has the interface behind its `:` has to have all of its methods. `main` does not need to know what the reports do. It has a list of them:

<!-- replace weblog/source/main.tempra: !void main( -->
```tempra
import reports;

!void main([]string arguments)
{
    if (arguments.length != 1)
    {
        console.printErrorLine("Say which log to read, such as: weblog small.log");
        return;
    }
    val watch = time.Stopwatch();
    val text = try files.readText(arguments[0]);
    var List<own *reports.Report> all = [new reports.Visitors {}, new reports.PopularPages {}, new reports.Problems {}];
    var broken = 0;
    for (line in text.lines())
    {
        val request = requests.parseLine(line);
        if (request == null)
        {
            broken += 1;
            continue;
        }
        for (var report in all)
        {
            report.add(request);
        }
    }
    for (report in all)
    {
        report.print();
    }
    console.printErrorLine("({broken} broken lines, {watch.elapsed():.1})");
}
```
```console
$ tempra run weblog small.log
3 visitors got 0.02 MB
Popular pages
       3  /index.html
       1  /style.css
Problems
       2  404 /shoes.html
       1  500 /order
(1 broken lines, …)
```

The project has two programs now, so `tempra run` needs the name of the one that you mean.

The items of a list all have the same size, but reports do not. So the list holds pointers. `new` puts a value into memory of its own and gives you an `own *`, a pointer that owns the value. When the list ends, the reports end with it. You never free anything yourself.

The last line goes to the *error output* with `printErrorLine`. If you write the report into a file, with `weblog small.log > report.txt`, the time still shows up in the terminal and not in the report.

```console
$ tempra build -O2
built build/O2/weblog
built build/O2/make
$ ./build/O2/weblog large.log
2540 visitors got 5055.33 MB
Popular pages
  143007  /hats.html
  142853  /style.css
  142658  /order
Problems
   28817  500 /index.html
   28805  404 /index.html
   28784  404 /style.css
   28710  500 /hats.html
   28686  500 /order
   28670  404 /hats.html
   28542  404 /shoes.html
   28542  500 /shoes.html
   28505  404 /order
   28491  500 /style.css
(0 broken lines, …)
```

One thing could still be better. `Problems` puts together a text such as `404 /order` for each problem, also if it is known already. The second exercise is about that.

## What you know now

- **Every value has one owner.** When the owner ends, the value ends. That is why nobody has to free memory, and nobody can forget it.
- **Others borrow.** A `str`, a slice, a pointer and a `ref struct` look at something that belongs to somebody else. They cost nothing, and the compiler makes sure that they never outlive the owner.
- **While somebody looks, nobody changes.** That is what stops the last kind of surprises.
- **An interface** says what types have in common, and a list of `own *Report` can hold any of them.
- **Measure before you make something better**, and build with `-O2` for that. Copies of short texts are cheap in Tempra. A million that you keep are not.

The whole project is in [`finished/04-read-a-server-log`](finished/04-read-a-server-log/weblog). The chapter [Who owns what](../guide.md#who-owns-what) of the guide says the same in other words, and has a table of the messages that you may meet.

## Go on by yourself

1. Add a report for the busiest hours. The hour is in the time, between the first and the second `:`.
2. Let `Problems` have a `Counter` for each status instead, in a `Map<int32, Counter>`. Is it faster? `getOrAdd` needs a value to add, and `Counter {}` costs nothing.
3. Read several logs: `weblog monday.log tuesday.log`. Where does the loop over the files have to go, and why can the text of one file end before the next one is read?

**Next:** [5. Make a website from text files](05-make-a-website.md), where the program writes more than it reads.
