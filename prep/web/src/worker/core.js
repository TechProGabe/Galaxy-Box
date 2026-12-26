// The prep library in WebAssembly. The other side of these functions is src/abi.rs.

const TEXTS = ["error", "bug", "disc", "note", "goodNote", "path", "root", "skipped"];
const PATHS = 0, DATA = 1, TEST = 2, COMPANION = 3;

class CoreError extends Error {
  constructor(message, { key = false, bug = false } = {}) {
    super(message);
    this.key = key; // another key file could help
    this.bug = bug; // the tool's fault, not the dump's
  }
}

class Core {
  // hooks: size, read, progress, output, pull, write, as far as this worker needs them.
  constructor(module, hooks) {
    const here = (at, length) => new Uint8Array(this.wasm.memory.buffer, at, length);
    const text = (at, length) => new TextDecoder().decode(here(at, length));
    this.said = {};
    const gx = {
      size: (file) => hooks.size(file),
      read: (file, offset, to, length) => hooks.read(file, offset, here(to, length)),
      progress: (done, total) => hooks.progress(done, total),
      text: (what, at, length) => (this.said[TEXTS[what]] ??= []).push(text(at, length)),
      output: (path, pathLength, kind, flags, at, length) =>
        hooks.output({ path: text(path, pathLength), kind, flags, data: here(at, length).slice() }),
      pull: (to, length) => hooks.pull(here(to, length)),
      write: (part, offset, at, length) => hooks.write(part, offset, here(at, length)),
    };
    this.wasm = new WebAssembly.Instance(module, { gx }).exports;
    this.wasm.gx_start();
    this.here = here;
  }

  input(number, bytes) {
    const at = this.wasm.gx_input(number, bytes.length);
    this.here(at, bytes.length).set(bytes);
  }

  // Calls a function and gives what it returned and said.
  call(name, ...values) {
    this.said = {};
    let result;
    try {
      result = this.wasm[name](...values);
    } catch (e) {
      if (!(e instanceof WebAssembly.RuntimeError)) throw e;
      const why = this.said.bug?.[0] ?? "The tool stopped without a reason. Your browser may be out of memory.";
      throw new CoreError(why, { bug: true });
    }
    return { result, said: this.said };
  }

  // The same for a function that gives `bad` when it failed.
  must(bad, name, ...values) {
    const { result, said } = this.call(name, ...values);
    if (result === bad) throw new CoreError(said.error[0]);
    return { result, said };
  }
}
