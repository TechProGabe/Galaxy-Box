// The workers behind the page. A job is one dump: check() it, then build() a pack from it. stop() ends everything at once.

const embedded = (id) => document.getElementById(id).textContent;

const compiled = () =>
  (compiled.once ??= WebAssembly.compile(Uint8Array.from(atob(embedded("wasm")), (c) => c.charCodeAt(0))));

function startWorker() {
  // A page opened from a file can't load a worker by address, but it can from its own memory.
  startWorker.url ??= URL.createObjectURL(new Blob([embedded("worker")], { type: "text/javascript" }));
  return new Worker(startWorker.url);
}

// Each has its own copy of the library, so more of them cost memory, and one reader can't feed many.
const converterCount = () => Math.max(1, Math.min(4, (navigator.hardwareConcurrency || 2) - 1));

class Job {
  // dump: as pick.js gives it. onProgress(done, total) is called while a step runs, and onCopy() before one more step that only
  // some browsers need.
  constructor(dump, onProgress, onCopy) {
    this.dump = dump;
    this.onCopy = onCopy;
    this.onProgress = onProgress;
    this.workers = [];
  }

  // Runs one step in the reader. on() sees every message; the step ends with the one named `last`.
  run(message, last, on, transfer = []) {
    return new Promise((good, bad) => {
      this.fail = bad;
      this.reader.onmessage = ({ data }) => {
        if (data.is === "failed") bad(data);
        else if (data.is === "progress") this.onProgress(data.done, data.total);
        else if (data.is === last) good(data);
        else on(data);
      };
      this.reader.postMessage(message, transfer);
    });
  }

  worker() {
    const worker = startWorker();
    this.workers.push(worker);
    worker.onerror = (e) => {
      e.preventDefault();
      this.fail?.({ message: `This browser couldn't run the tool (${e.message || "a worker didn't start"}). Use Chrome or Edge.`, bug: true });
    };
    return worker;
  }

  async check() {
    const module = await compiled();
    if (this.stopped) return new Promise(() => {});
    this.reader = this.worker();
    const { image, files, paths, key } = this.dump;
    const testDol = JSON.parse(embedded("test-dol"));
    let chosen = image ? [image] : files;
    let copied, keyBytes;
    if (!(await this.run({ do: "hello" }, "ready")).canRead) {
      const checking = this.onCopy();
      this.place = await copyDump(chosen, this.onProgress, () => this.stopped);
      if (this.stopped) return this.letGo(), new Promise(() => {});
      checking();
      copied = { folder: this.place.name, sizes: chosen.map((file) => file.size) };
      chosen = null;
    }
    if (key) {
      try {
        // Far more than a key, so that a wrong file is refused instead of cut to fit.
        keyBytes = new Uint8Array(await key.slice(0, 4096).arrayBuffer());
      } catch {
        throw { message: "Your computer couldn't read the key file. Choose it again.", key: true };
      }
    }
    return this.run({ do: "check", module, chosen, copied, paths, key: keyBytes, testDol }, "checked");
  }

  // The copy of the dump, if there is one.
  async letGo() {
    const { place } = this;
    this.place = null;
    await place?.close();
  }

  // program: what is in the player's default.xbe, for an Xbox ISO. Without, the pack's own files.
  async build(save, program) {
    this.save = save;
    const module = await compiled();
    if (this.stopped) return new Promise(() => {});
    const ports = [];
    for (let i = 0; i < converterCount(); i++) {
      const { port1, port2 } = new MessageChannel();
      this.worker().postMessage({ do: "convert", module, port: port2 }, [port2]);
      ports.push(port1);
    }
    // One write after another, however fast they come.
    let writes = Promise.resolve();
    const failure = (e) => ({
      message: `Saving the pack failed (${e.message}). Check that there is enough free space, then try again.`,
      saving: true,
    });
    const write = ({ part, offset, bytes }) => {
      const length = bytes.length;
      writes = writes.then(async () => {
        if (this.stopped) return;
        await save.write(part, offset, bytes);
        // Unless the save gave it to somebody.
        discard(bytes.buffer);
        this.reader.postMessage({ do: "saved", bytes: length });
      });
      writes.catch((e) => this.fail(failure(e)));
    };
    const built = await this.run({ do: "build", partBytes: PART_BYTES, program, ports }, "built", write, ports);
    try {
      await writes;
      if (this.stopped) return new Promise(() => {});
      // Makes room before the player saves the files.
      this.workers.forEach((worker) => worker.terminate());
      await this.letGo();
      const result = { ...built, ...(await save.finish()) };
      // Files in a folder are the player's now. Others go when the player is done with them.
      if (result.folder !== undefined) this.save = null;
      return result;
    } catch (e) {
      throw failure(e);
    }
  }

  // A stopped job never calls back.
  async stop() {
    this.stopped = true;
    this.fail = () => {};
    this.workers.forEach((worker) => worker.terminate());
    const save = this.save;
    this.save = null;
    await save?.abandon();
    await this.letGo();
  }
}
