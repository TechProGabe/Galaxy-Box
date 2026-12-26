// A folder on the disk that the browser keeps for this page and that nobody else sees. Not in every browser, and in some not in a
// private window.

const PLACES = ["galaxy-box-dump", "galaxy-box"];

class Place {
  // Null if another tab with the page has this place. The browser itself lets go when a tab is closed.
  static async open(name) {
    // This tab itself may still be clearing up.
    await clearing;
    return Place.take(name);
  }

  static async take(name) {
    const letGo = await new Promise((good, bad) => {
      navigator.locks
        .request(name, { ifAvailable: true }, (lock) => (lock ? new Promise((free) => good(free)) : good(null)))
        .catch(bad);
    });
    if (!letGo) return null;
    const place = new Place();
    Object.assign(place, { name, letGo });
    try {
      place.root = await navigator.storage.getDirectory();
      await place.clear();
      place.folder = await place.root.getDirectoryHandle(name, { create: true });
      place.writer = startWorker();
      // Now, while the player looks, and not in the middle of the work.
      await place.write("try", 0, new Uint8Array(1));
      return place;
    } catch (e) {
      place.writer?.terminate();
      letGo();
      // Safari gives no reason at all in a private window.
      const why = e?.message ? ` (${e.message})` : "";
      throw new Problem(`This browser can't keep files for this page${why}. If this is a private window, open the page in a normal one. ` +
        "Otherwise use Chrome or Edge.");
    }
  }

  // By a worker, which can write straight into the file. createWritable() would write another one first, and Safari never removes those.
  ask(message, transfer = []) {
    return new Promise((good, bad) => {
      this.writer.onmessage = ({ data }) => (data.is === "failed" ? bad(new Error(data.message)) : good());
      this.writer.onerror = (e) => (e.preventDefault(), bad(new Error(e.message || "a worker didn't start")));
      this.writer.postMessage(message, transfer);
    });
  }

  // One at a time. `bytes` is gone afterwards.
  write(name, offset, bytes) {
    return this.ask({ do: "put", place: this.name, name, offset, bytes }, [bytes.buffer]);
  }

  // Before anybody else can read the files.
  finishWriting() {
    return this.ask({ do: "putAll" });
  }

  // A worker that was just stopped can hold on to a file for a moment more. If it never lets go, the next visit clears up.
  async clear() {
    for (let i = 0; i < 50; i++) {
      try {
        return await this.root.removeEntry(this.name, { recursive: true });
      } catch (e) {
        if (e?.name === "NotFoundError") return;
        await new Promise((resolve) => setTimeout(resolve, 100));
      }
    }
  }

  async close() {
    this.writer.terminate();
    await this.clear();
    this.letGo();
  }
}

const TAKEN = "This page is open in another tab that is making or keeping files. Finish there first, or close that tab.";

let clearing;

// Removes what an earlier visit left behind, if the browser was closed in the middle of it.
function clearPlaces() {
  // A browser without such a place says so when it matters.
  clearing = Promise.all(PLACES.map((name) => Place.take(name).then((place) => place?.close(), () => {})));
}

// Safari lets no worker read a file, neither the player's nor any other, when the page itself is a file. A worker can read what is
// in this place, so there the dump is copied into it first: all files in one, in the given order.
async function copyDump(files, onProgress, isStopped) {
  const place = await Place.open(PLACES[0]);
  if (!place) throw new Problem(TAKEN);
  try {
    const total = files.reduce((sum, file) => sum + file.size, 0);
    let done = 0;
    for (const file of files) {
      for (let at = 0; at < file.size && !isStopped(); at += 4 << 20) {
        const bytes = await file.slice(at, at + (4 << 20)).arrayBuffer().catch(() => {
          throw new Problem(`Your computer couldn't read ${file.name}. Choose it again.`);
        });
        const length = bytes.byteLength;
        await place.write("dump", done, new Uint8Array(bytes));
        done += length;
        onProgress(done, total);
      }
    }
    if (!isStopped()) await place.finishWriting();
    return place;
  } catch (e) {
    await place.close();
    if (e instanceof Problem) throw e;
    throw new Problem(`This browser has to copy the dump before it can read it, and that failed (${e?.message ?? "no reason given"}). Check that ` +
      "there is enough free space, or use Chrome or Edge.");
  }
}
