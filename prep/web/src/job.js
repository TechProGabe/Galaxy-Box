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
  // dump: as pick.js gives it. onProgress(done, total) is called while a step runs.
  constructor(dump, onProgress) {
    this.dump = dump;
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
    return this.run({ do: "check", module, chosen: image ? [image] : files, paths, key, testDol }, "checked");
  }

  async build(save) {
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
        discard(bytes.buffer);
        this.reader.postMessage({ do: "saved", bytes: length });
      });
      writes.catch((e) => this.fail(failure(e)));
    };
    const built = await this.run({ do: "build", partBytes: save.partBytes, ports }, "built", write, ports);
    try {
      await writes;
      if (this.stopped) return new Promise(() => {});
      const result = { ...built, ...(await save.finish()) };
      this.save = null;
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
  }
}
