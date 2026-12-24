# std.testing

What `tempra test` and `expect` use. Programs do not need this module.

| Name | What it is |
|---|---|
| [`checkExpectation`](#checkexpectation) | `expect` calls this. |
| [`startTest`](#starttest) | The start of the program calls this before each test. |
| [`endTest`](#endtest) | The start of the program calls this after each test. |

### checkExpectation

```tempra declaration
void checkExpectation(bool isGood, str place, str code, bool isComparison, Format left, Format right)
```

`expect` calls this. The two sides are those of a comparison, or empty.

### startTest

```tempra declaration
bool startTest(usize index, str name)
```

The start of the program calls this before each test. The compiler runs it with the
number of the first test and a file. That file always has the number of the test that
runs, so the compiler knows which one stopped the program.

### endTest

```tempra declaration
void endTest(str name, bool hasFailed)
```

The start of the program calls this after each test.
