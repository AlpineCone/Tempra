// Runs a program that Tempra built, in a page or in Node. The compiler fills in the names.
const wasmFile = "@wasm@";
const parts = [@parts@];

const isNode = globalThis.process?.versions?.node !== undefined;
const node = isNode ? await import("node:fs") : null;
const decoder = new TextDecoder();
const encoder = new TextEncoder();

let exports = null;
let memory = null;
let hasEnded = false;
let keeps = 0; // How many reasons there are for the program to go on after `main`.

class End extends Error {
  constructor(code) {
    super(`the program ended with ${code}`);
    this.code = code;
  }
}

// ------------------------------------------------------------ for the files of a program

/// What a JavaScript file of the program gets.
const web = {
  /// The memory of the program as a whole. It has to be asked for again after every call into the
  /// program, because it can grow.
  get memory() {
    return memory.buffer;
  },
  get exports() {
    return exports;
  },
  /// A part of the memory, without a copy.
  bytes(address, size) {
    return new Uint8Array(memory.buffer, address >>> 0, size >>> 0);
  },
  /// A text of Tempra, as its address and length. Without a length, it is one of C.
  text(address, size) {
    const start = address >>> 0;
    if (size === undefined) {
      const all = new Uint8Array(memory.buffer);
      size = all.indexOf(0, start) - start;
    }
    return decoder.decode(new Uint8Array(memory.buffer, start, size >>> 0));
  },
  /// Copies a text into memory that the program gave. Returns how many bytes there are.
  putText(text, address, size) {
    return encoder.encodeInto(text, this.bytes(address, size)).written;
  },
  /// Calls a function of the program by its address, unless the program has ended.
  call(address, ...values) {
    return inside(() => exports.__indirect_function_table.get(address)(...values));
  },
  /// Numbers for objects of JavaScript, because a program can only keep numbers. 0 is none.
  keep(object) {
    if (object === null || object === undefined) {
      return 0;
    }
    const number = freeNumbers.pop() ?? objects.length;
    objects[number] = object;
    return number;
  },
  get(number) {
    return objects[number];
  },
  release(number) {
    if (number !== 0 && objects[number] !== undefined) {
      objects[number] = undefined;
      freeNumbers.push(number);
    }
  },
  /// The program goes on after `main` until `letEnd` was called as often as this.
  stayAlive() {
    ++keeps;
  },
  letEnd() {
    --keeps;
    finishIfDone();
  },
  /// Stops the program with an error, for a promise that failed.
  fail(problem) {
    stop(problem);
  },
  get hasEnded() {
    return hasEnded;
  },
  isNode,
};
const objects = [null];
const freeNumbers = [];

// ------------------------------------------------------------------- output and errors

const lines = ["", "", ""];

function write(file, address, size) {
  const bytes = web.bytes(address, size);
  if (isNode) {
    return files.write(file, bytes);
  }
  if (file !== 1 && file !== 2) {
    return -errors.EBADF;
  }
  // The console shows whole lines.
  const all = (lines[file] + decoder.decode(bytes)).split("\n");
  lines[file] = all.pop();
  all.forEach((line) => show(file, line));
  return bytes.length;
}

function show(file, line) {
  (file === 2 ? console.error : console.log)(line);
  const output = document.getElementById("output");
  if (output !== null) {
    const made = document.createElement("div");
    made.textContent = line === "" ? "\u00a0" : line;
    made.className = file === 2 ? "error" : "";
    output.append(made);
  }
}

function finish(code) {
  if (hasEnded) {
    return;
  }
  hasEnded = true;
  if (isNode) {
    process.exitCode = code;
    return;
  }
  [1, 2].filter((file) => lines[file] !== "").forEach((file) => show(file, lines[file]));
  document.dispatchEvent(new CustomEvent("tempraend", { detail: code }));
}

function stop(problem) {
  if (problem instanceof End) {
    finish(problem.code);
    return;
  }
  if (!hasEnded) {
    if (problem instanceof WebAssembly.RuntimeError && problem.message.includes("unreachable")) {
      // The program has said why itself.
    } else if (isNode) {
      process.stderr.write(`${problem?.stack ?? problem}\n`);
    } else {
      console.error(problem);
      show(2, String(problem));
    }
    finish(134);
  }
}

/// Runs code of the program. If it stops there, nothing of it runs again.
function inside(work) {
  if (hasEnded) {
    return undefined;
  }
  try {
    return work();
  } catch (problem) {
    stop(problem);
    return undefined;
  }
}

function finishIfDone() {
  if (keeps === 0 && result !== null) {
    inside(() => exports.tempraFinish(result));
  }
}

// ------------------------------------------------------------------------------ files

/// Their numbers in Linux.
const errors = { ENOENT: 2, EBADF: 9, EACCES: 13, EEXIST: 17, ENOTDIR: 20, EISDIR: 21, EINVAL: 22, EMFILE: 24, ENOSPC: 28 };

/// Programs in Node can use files, which is how their tests report to the compiler. Pages have none.
const files = {
  places: new Map(), // Where each open file goes on reading and writing. Not for the first three.
  attempt(work) {
    while (true) {
      try {
        return work();
      } catch (problem) {
        if (problem.code !== "EAGAIN") {
          return -(errors[problem.code] ?? 5);
        }
      }
    }
  },
  open(address, size, flags, mode) {
    if (!isNode) {
      return -errors.ENOENT;
    }
    const known = node.constants;
    const own = [known.O_RDONLY, known.O_WRONLY, known.O_RDWR][flags & 3] | (flags & 0o100 ? known.O_CREAT : 0) |
      (flags & 0o200 ? known.O_EXCL : 0) | (flags & 0o1000 ? known.O_TRUNC : 0) | (flags & 0o2000 ? known.O_APPEND : 0);
    return this.attempt(() => {
      const file = node.openSync(web.text(address, size), own, mode);
      this.places.set(file, flags & 0o2000 ? null : 0);
      return file;
    });
  },
  read(file, address, size) {
    if (!isNode) {
      return file === 0 ? 0 : -errors.EBADF;
    }
    return this.attempt(() => {
      const count = node.readSync(file, web.bytes(address, size), 0, size, this.places.get(file) ?? null);
      this.move(file, count);
      return count;
    });
  },
  write(file, bytes) {
    return this.attempt(() => {
      const count = node.writeSync(file, bytes, 0, bytes.length, this.places.get(file) ?? null);
      this.move(file, count);
      return count;
    });
  },
  move(file, count) {
    if (this.places.has(file) && this.places.get(file) !== null) {
      this.places.set(file, this.places.get(file) + count);
    }
  },
  seek(file, distance, origin) {
    if (!this.places.has(file)) {
      return -errors.EINVAL;
    }
    return this.attempt(() => {
      const start = origin === 0 ? 0 : origin === 1 ? this.places.get(file) : node.fstatSync(file).size;
      if (start + distance < 0) {
        return -errors.EINVAL;
      }
      this.places.set(file, start + distance);
      return start + distance;
    });
  },
  close(file) {
    if (!this.places.delete(file)) {
      return -errors.EBADF;
    }
    return this.attempt(() => {
      node.closeSync(file);
      return 0;
    });
  },
};

// ------------------------------------------------------------------------------ start

const values = (isNode ? process.argv.slice(1) : [location.pathname]).map((value) => encoder.encode(value));

const own = {
  write,
  open: (...values) => files.open(...values),
  read: (...values) => files.read(...values),
  seek: (...values) => files.seek(...values),
  close: (...values) => files.close(...values),
  now: (isDate) => (isDate ? performance.timeOrigin + performance.now() : performance.now()),
  random(address, size) {
    // The browser gives at most this much at once.
    for (let start = 0; start < size; start += 65536) {
      crypto.getRandomValues(web.bytes(address + start, Math.min(size - start, 65536)));
    }
  },
  end(code) {
    throw new End(code);
  },
  argumentSize: (index) => values[index].length,
  argument: (index, address) => web.bytes(address, values[index].length).set(values[index]),
};

async function load(imports) {
  const place = new URL(wasmFile, import.meta.url);
  if (isNode) {
    return WebAssembly.instantiate(node.readFileSync(place), imports);
  }
  const answer = await fetch(place);
  if (!answer.ok) {
    throw new Error(`cannot load ${place}: ${answer.status}`);
  }
  // Faster, but only if the server knows the type of the file.
  return answer.headers.get("Content-Type")?.startsWith("application/wasm")
    ? WebAssembly.instantiateStreaming(answer, imports)
    : WebAssembly.instantiate(await answer.arrayBuffer(), imports);
}

let result = null;
try {
  const env = {};
  for (const part of parts) {
    const made = (await import(part)).default;
    Object.assign(env, typeof made === "function" ? await made(web) : made);
  }
  const { instance } = await load({ tempra: own, env });
  exports = instance.exports;
  memory = exports.memory;
  inside(() => {
    result = exports.tempraStart(values.length);
  });
  finishIfDone();
} catch (problem) {
  stop(problem);
}
