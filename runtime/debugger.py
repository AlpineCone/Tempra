"""Shows the values of Tempra in GDB and LLDB as the language sees them.

`tempra debug` loads this. In a debugger that was started in another way, use
`source debugger.py` in GDB or `command script import debugger.py` in LLDB.
"""

MOST_LETTERS = 2000


def describe(value):
    """What a value is: its kind and what belongs to that, or None for one that is shown as it is.

    ("text", address, count) | ("list", first, count) | ("map", keys, values) |
    ("none", text) | ("one", value) | ("case", name, parts)
    """
    names = value.names()
    if names[:3] == ["data", "usedLength", "capacity"]:
        return "text", value.part("data"), value.part("usedLength").number()
    if names[:3] == ["start", "usedLength", "capacity"]:
        return "list", value.part("start"), value.part("usedLength").number()
    if names == ["pointer", "length"]:
        kind = "text" if value.title() == "str" else "list"
        return kind, value.part("pointer"), value.part("length").number()
    if names[:3] == ["keyList", "valueList", "slots"]:
        return "map", value.part("keyList"), value.part("valueList")
    if names == ["map"] and value.title().startswith("Set<"):
        return describe(value.part("map").part("keyList"))
    if names == ["value", "isPresent"]:
        return ("one", value.part("value")) if value.part("isPresent").number() else ("none", "null")
    if names[-1:] == ["hasFailed"]:
        if value.part("hasFailed").number():
            return "case", "fail", [("error", value.part("error"))]
        return ("one", value.part("value")) if "value" in names else ("none", "done")
    if names[:1] == ["variant"]:
        name = value.part("variant").written()
        parts = value.part(name) if name in names else None
        return "case", "." + name, [(each, parts.part(each)) for each in parts.names()] if parts else []
    return None


def isSensible(count):
    """A variable that has no value yet can have any length."""
    return 0 <= count < 1 << 40


# ------------------------------------------------------------------------ GDB


class GdbValue:
    def __init__(self, value):
        self.value = value

    def names(self):
        kind = self.value.type.strip_typedefs()
        return [each.name for each in kind.fields()] if kind.code == gdb.TYPE_CODE_STRUCT else []

    def title(self):
        kind = self.value.type
        return kind.name or kind.tag or ""

    def part(self, name):
        return GdbValue(self.value[name])

    def number(self):
        return int(self.value)

    def written(self):
        return str(self.value)


class GdbPrinter:
    def __init__(self, value, what):
        self.value = value
        self.what = what

    def to_string(self):
        kind = self.what[0]
        if kind == "text":
            count = self.what[2]
            if not isSensible(count):
                return "no value yet"
            shown = self.what[1].value.lazy_string(length=min(count, MOST_LETTERS), encoding="utf-8")
            return shown
        if kind == "list":
            return "%s, length %d" % (GdbValue(self.value).title(), self.what[2])
        if kind == "map":
            return "%s, length %d" % (GdbValue(self.value).title(), self.what[1].part("usedLength").number())
        if kind == "one":
            return self.what[1].value
        return self.what[1]


class GdbParent(GdbPrinter):
    def display_hint(self):
        return {"list": "array", "map": "map"}.get(self.what[0])

    def children(self):
        kind = self.what[0]
        if kind == "list" and isSensible(self.what[2]):
            for i in range(self.what[2]):
                yield "[%d]" % i, self.what[1].value[i]
        if kind == "map":
            for i in range(self.what[1].part("usedLength").number()):
                yield "key %d" % i, self.what[1].part("start").value[i]
                yield "value %d" % i, self.what[2].part("start").value[i]
        if kind == "case":
            for name, part in self.what[2]:
                yield name, part.value


def printerFor(value):
    if value.type.strip_typedefs().code != gdb.TYPE_CODE_STRUCT:
        return None
    what = describe(GdbValue(value))
    if what is None:
        return None
    return GdbParent(value, what) if what[0] in ("list", "map", "case") else GdbPrinter(value, what)


# ----------------------------------------------------------------------- LLDB


class LldbValue:
    def __init__(self, value):
        self.value = value.GetNonSyntheticValue()

    def names(self):
        kind = self.value.GetType().GetCanonicalType()
        return [kind.GetFieldAtIndex(i).GetName() for i in range(kind.GetNumberOfFields())]

    def title(self):
        return self.value.GetType().GetName() or ""

    def part(self, name):
        return LldbValue(self.value.GetChildMemberWithName(name))

    def number(self):
        return self.value.GetValueAsUnsigned()

    def written(self):
        return self.value.GetValue() or ""

    def item(self, i, name):
        element = self.value.GetType().GetPointeeType()
        return self.value.CreateValueFromAddress(name, self.number() + i * element.GetByteSize(), element)


def isKnown(kind, _):
    """Whether a type is one of those that `describe` knows."""
    kind = kind.GetCanonicalType()
    names = [kind.GetFieldAtIndex(i).GetName() for i in range(min(kind.GetNumberOfFields(), 64))]
    return (
        names[1:3] == ["usedLength", "capacity"]
        or names == ["pointer", "length"]
        or names[:3] == ["keyList", "valueList", "slots"]
        or (names == ["map"] and (kind.GetName() or "").startswith("Set<"))
        or names == ["value", "isPresent"]
        or names[-1:] == ["hasFailed"]
        or names[:1] == ["variant"]
    )


def summary(value, _):
    what = describe(LldbValue(value))
    kind = what[0]
    if kind == "text":
        count = what[2]
        if not isSensible(count):
            return "no value yet"
        if count == 0:
            return '""'
        failure = lldb.SBError()
        found = value.GetProcess().ReadMemory(what[1].number(), min(count, MOST_LETTERS), failure)
        if failure.Fail():
            return "no value yet"
        text = found.decode("utf-8", "replace").replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
        return '"%s"%s' % (text, "..." if count > MOST_LETTERS else "")
    if kind == "list":
        return "length %d" % what[2]
    if kind == "map":
        return "length %d" % what[1].part("usedLength").number()
    if kind == "one":
        inner = what[1].value
        return inner.GetSummary() or inner.GetValue() or "present"
    return what[1]


class LldbChildren:
    def __init__(self, value, _):
        self.value = value
        self.update()

    def update(self):
        self.what = describe(LldbValue(self.value)) or ("none", "")
        self.count = 0
        kind = self.what[0]
        if kind == "list" and isSensible(self.what[2]):
            self.count = self.what[2]
        elif kind == "map":
            self.count = 2 * self.what[1].part("usedLength").number()
        elif kind == "one":
            inner = self.what[1].value
            self.count = 1 if inner.MightHaveChildren() else 0
        elif kind == "case":
            self.count = len(self.what[2])
        return False

    def num_children(self):
        return self.count

    def has_children(self):
        return self.count != 0

    def get_child_index(self, name):
        return int(name.strip("[]")) if name.strip("[]").isdigit() else -1

    def get_child_at_index(self, i):
        if not 0 <= i < self.count:
            return None
        kind = self.what[0]
        if kind == "list":
            return self.what[1].item(i, "[%d]" % i)
        if kind == "map":
            side = self.what[1 + i % 2]
            return side.part("start").item(i // 2, "%s %d" % ("value" if i % 2 else "key", i // 2))
        if kind == "one":
            return self.what[1].value
        return self.what[2][i][1].value


def __lldb_init_module(debugger, _):
    for kind, option, name in (("summary", "-e -F", "summary"), ("synthetic", "-l", "LldbChildren")):
        debugger.HandleCommand(
            "type %s add -w tempra %s %s.%s --recognizer-function %s.isKnown" % (kind, option, __name__, name, __name__)
        )
    debugger.HandleCommand("type category enable tempra")


def launchWhenConfigured():
    """Lets GDB 14 and 15 wait with the program until the editor has sent its breakpoints, as newer versions do."""
    try:
        import sys

        # The package has a variable of the same name.
        import gdb.dap.server

        server = sys.modules["gdb.dap.server"]
        commands = server._commands
        if hasattr(server, "DeferredRequest"):
            return
        start = commands["launch"]
        finish = commands["configurationDone"]
    except (ImportError, AttributeError, KeyError):
        return
    waiting = []
    done = []

    def launch(**arguments):
        if done:
            return start(**arguments)
        waiting.append(arguments)

    def configurationDone(**arguments):
        finish(**arguments)
        done.append(True)
        if waiting:
            start(**waiting.pop())

    commands["launch"] = launch
    commands["configurationDone"] = configurationDone


try:
    import gdb
except ImportError:
    import lldb
else:
    gdb.pretty_printers.append(printerFor)
    launchWhenConfigured()
