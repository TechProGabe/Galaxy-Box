// One script for three kinds of worker. The page starts one reader and, for building, several converters; and in some browsers a
// writer, which only does what save/place.js asks of it.
//
// The reader opens the dump, hands files to the converters through message ports, and puts what comes back into the pack
// in the planned order. So the pack is the same whichever converter finishes first, and the same as gxprep's.

const PIECE = 1 << 20;
// Data on its way through at any time: files being converted, results waiting for their turn. One file bigger than this
// goes through alone.
const IN_FLIGHT = 64 << 20;
// Written, but not yet taken by the browser.
const UNSAVED = 16 << 20;
// WebAssembly memory never shrinks. A converter that grew past this starts afresh.
const CONVERTER_MEMORY = 96 << 20;

function serve(work) {
  return async (event) => {
    try {
      await work(event.data);
    } catch (e) {
      const { key = false, bug = !(e instanceof CoreError) } = e;
      postMessage({ is: "failed", message: e.message || String(e), key, bug });
    }
  };
}

// --- converter ---

function startConverter(module, port) {
  let core, outputs;
  port.onmessage = ({ data: { n, path, data, companion } }) => {
    outputs = [];
    let failed = null;
    try {
      core ??= new Core(module, { output: (o) => outputs.push(o) });
      core.input(PATHS, new TextEncoder().encode(path));
      core.input(DATA, new Uint8Array(data));
      discard(data);
      if (companion) core.input(COMPANION, companion);
      core.must(0, "gx_convert", companion ? 1 : 0);
    } catch (e) {
      failed = { message: e.message || String(e) };
      core = null;
    }
    if (core?.wasm.memory.buffer.byteLength > CONVERTER_MEMORY) core = null;
    port.postMessage({ n, failed, outputs }, outputs.map((o) => o.data.buffer));
    outputs = null;
  };
}

// --- writer ---

const open = new Map();

async function put({ place, name, offset, bytes }) {
  let file = open.get(name);
  if (!file) {
    const folder = await (await navigator.storage.getDirectory()).getDirectoryHandle(place);
    file = await (await folder.getFileHandle(name, { create: true })).createSyncAccessHandle();
    open.set(name, file);
  }
  if (file.write(bytes, { at: offset }) !== bytes.length) throw new Error("the disk is full");
  discard(bytes.buffer);
  postMessage({ is: "put" });
}

async function putAll() {
  for (const file of open.values()) {
    await file.flush();
    await file.close();
  }
  open.clear();
  postMessage({ is: "put" });
}

// --- reader ---

// What goes along with a file whose converter needs another one.
let core, files, companion;
const reader = new FileReaderSync();

function canRead() {
  try {
    return reader.readAsArrayBuffer(new Blob(["abc"])).byteLength === 3;
  } catch {
    return false;
  }
}

// The dump where the page copied it (save/place.js), if this browser needs that.
let copy;

async function openCopy(folder, sizes) {
  const root = await navigator.storage.getDirectory();
  const file = await (await root.getDirectoryHandle(folder)).getFileHandle("dump");
  copy = await file.createSyncAccessHandle();
  let start = 0;
  return sizes.map((size) => ({ size, start: (start += size) - size }));
}

function readSlice(file, offset, to) {
  try {
    const from = files[file];
    if (from instanceof Uint8Array) return to.set(from.subarray(offset, offset + to.length)), 0;
    if (copy) return copy.read(to, { at: from.start + offset }) === to.length ? 0 : 3;
    const bytes = reader.readAsArrayBuffer(from.slice(offset, offset + to.length));
    if (bytes.byteLength !== to.length) return 3;
    to.set(new Uint8Array(bytes));
    discard(bytes);
    return 0;
  } catch (e) {
    return { NotFoundError: 1, NotReadableError: 2, SecurityError: 2 }[e.name] ?? 3;
  }
}

async function check({ module, chosen, copied, paths, key, testDol }) {
  files = copied ? await openCopy(copied.folder, copied.sizes) : chosen;
  let last = 0;
  core = new Core(module, {
    size: (file) => files[file].size ?? files[file].length,
    read: readSlice,
    progress(done, total) {
      const now = performance.now();
      if (now - last < 100 && done < total) return;
      last = now;
      postMessage({ is: "progress", done, total });
    },
    output: (o) => (companion = o.data),
    pull: (to) => pull(to),
    write: (part, offset, bytes) => write(part, offset, bytes),
  });
  if (paths) core.input(PATHS, new TextEncoder().encode(paths.join("\0")));
  if (testDol) core.input(TEST, Uint8Array.from(testDol.match(/../g), (pair) => parseInt(pair, 16)));
  if (key) {
    core.input(DATA, key);
    key.fill(0);
  }
  const { result, said } = core.call("gx_check", paths ? 1 : 0, key ? 1 : 0);
  if (result) throw new CoreError(said.error[0], { key: result === 2 });
  postMessage({ is: "checked", disc: said.disc[0], notes: said.note ?? [], goodNotes: said.goodNote ?? [] });
}

// The file that is being added to the pack.
let adding, added;

function pull(to) {
  const n = Math.min(to.length, adding.length - added);
  to.set(adding.subarray(added, added + n));
  added += n;
  return n;
}

// Small writes are put together before they go to the page.
const pending = { part: 0, offset: 0, buffer: new Uint8Array(4 << 20), used: 0 };
let unsaved = 0;

function write(part, offset, bytes) {
  const p = pending;
  if (p.used && (part !== p.part || offset !== p.offset + p.used)) flush();
  for (let at = 0; at < bytes.length; ) {
    if (!p.used) Object.assign(p, { part, offset: offset + at });
    const n = Math.min(bytes.length - at, p.buffer.length - p.used);
    p.buffer.set(bytes.subarray(at, at + n), p.used);
    p.used += n;
    at += n;
    if (p.used === p.buffer.length) flush();
  }
}

function flush() {
  if (!pending.used) return;
  const bytes = pending.buffer.slice(0, pending.used);
  unsaved += bytes.length;
  postMessage({ is: "write", part: pending.part, offset: pending.offset, bytes }, [bytes.buffer]);
  pending.used = 0;
}

let wake = () => {};
const something = () => new Promise((resolve) => (wake = resolve));

async function build({ partBytes, own, ports }) {
  const plan = core.must(-1, "gx_plan");
  const count = plan.result, skipped = plan.said.skipped ?? [];
  // For an Xbox ISO: Galaxy-Box's own files, which go in front of the pack.
  if (own) {
    core.input(PATHS, new TextEncoder().encode(own.map(({ name }) => name).join("\0")));
    files = [...files, ...own.map(({ bytes }) => bytes)];
  }
  core.must(0, "gx_pack_start", partBytes, own ? files.length - own.length : -1);

  const finished = new Map();
  const idle = [...ports];
  let inFlight = 0, sent = 0, written = 0, writtenBytes = 0, totalBytes = 0;
  const sizes = [];
  for (let n = 0; n < count; n++) {
    sizes.push(core.call("gx_file", n).result >>> 0);
    totalBytes += sizes[n];
  }
  for (const port of ports) {
    port.onmessage = ({ data }) => {
      idle.push(port);
      inFlight -= sizes[data.n];
      data.bytes = data.outputs.reduce((sum, o) => sum + o.data.length, 0);
      inFlight += data.bytes;
      finished.set(data.n, data);
      wake();
    };
  }

  const send = () => {
    const n = sent++;
    const path = core.call("gx_file", n).said.path[0];
    // The other file is read and unpacked here, once; the converters get the few KB they need of it.
    companion = undefined;
    const { result, said } = core.call("gx_companion", n);
    if (!result) {
      // Waits for its turn like any other failure.
      finished.set(n, { n, failed: { message: said.error[0] }, outputs: [], bytes: 0 });
      return;
    }
    let data;
    try {
      data = new Uint8Array(sizes[n]);
    } catch {
      throw new CoreError("Your browser ran out of memory. Close other tabs and programs, then try again.");
    }
    for (let at = 0; at < data.length; at += PIECE) {
      const length = Math.min(PIECE, data.length - at);
      data.set(core.here(core.must(0, "gx_piece", n, at, length).result, length), at);
    }
    inFlight += data.length;
    idle.pop().postMessage({ n, path, data: data.buffer, companion }, [data.buffer]);
  };

  const add = ({ n, failed, outputs, bytes }) => {
    // Only now, in the planned order: the message is then the same one every time.
    if (failed) throw new CoreError(failed.message, { bug: true });
    for (const o of outputs) {
      core.input(PATHS, new TextEncoder().encode(o.path));
      adding = o.data;
      added = 0;
      core.must(0, "gx_pack_add", o.kind, o.flags);
      discard(o.data.buffer);
      adding = o.data = null;
    }
    inFlight -= bytes;
    writtenBytes += sizes[n];
    postMessage({ is: "progress", done: writtenBytes, total: totalBytes });
  };

  while (written < count) {
    // Set before looking, so that nothing that happens meanwhile is missed.
    const change = something();
    if (finished.has(written) && unsaved <= UNSAVED) {
      const result = finished.get(written);
      finished.delete(written);
      written++;
      add(result);
    } else if (sent < count && idle.length && (!inFlight || inFlight + sizes[sent] <= IN_FLIGHT)) {
      send();
    } else {
      await change;
    }
    // Lets messages in.
    await new Promise((resolve) => {
      const { port1, port2 } = new MessageChannel();
      port1.onmessage = () => (port1.close(), resolve());
      port2.postMessage(0);
    });
  }
  const { result, said } = core.must(0, "gx_pack_finish");
  flush();
  postMessage({ is: "built", count: result, root: said.root[0], skipped });
}

onmessage = serve((message) => {
  if (message.do === "saved") {
    unsaved -= message.bytes;
    wake();
  } else if (message.do === "hello") {
    postMessage({ is: "ready", canRead: canRead() });
  } else {
    return { check, build, put, putAll, convert: ({ module, port }) => startConverter(module, port) }[message.do](message);
  }
});
