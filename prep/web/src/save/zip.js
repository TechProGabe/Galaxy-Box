// A ZIP file with nothing compressed, written while its files are still being made. So a browser that can't save into a folder gives
// the player one file, and a double click makes the folder of it.

const crcTables = (() => {
  const tables = Array.from({ length: 8 }, () => new Int32Array(256));
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? (c >>> 1) ^ 0xedb88320 : c >>> 1;
    tables[0][n] = c;
  }
  for (let n = 0; n < 256; n++) {
    for (let t = 1; t < 8; t++) tables[t][n] = (tables[t - 1][n] >>> 8) ^ tables[0][tables[t - 1][n] & 255];
  }
  return tables;
})();

// The CRC-32 of what came before, which was `crc`, and these bytes. Eight at a time: a pack has 3 GB of them.
function crc32(bytes, crc = 0) {
  const [t0, t1, t2, t3, t4, t5, t6, t7] = crcTables;
  let c = ~crc, i = 0;
  for (const end = bytes.length - 7; i < end; i += 8) {
    c ^= bytes[i] | (bytes[i + 1] << 8) | (bytes[i + 2] << 16) | (bytes[i + 3] << 24);
    c = t7[c & 255] ^ t6[(c >>> 8) & 255] ^ t5[(c >>> 16) & 255] ^ t4[c >>> 24] ^
      t3[bytes[i + 4]] ^ t2[bytes[i + 5]] ^ t1[bytes[i + 6]] ^ t0[bytes[i + 7]];
  }
  for (; i < bytes.length; i++) c = t0[(c ^ bytes[i]) & 255] ^ (c >>> 8);
  return ~c >>> 0;
}

// The CRC-32 of two pieces after each other, from the CRC of each and the length of the second. In the arithmetic of the CRC, moving
// the first one along by n bytes is multiplying it by x to the power of 8n.
function crcTogether(first, second, length) {
  const times = (a, b) => {
    let product = 0;
    for (let bit = 0x80000000; bit; bit >>>= 1) {
      if (a & bit) product ^= b;
      b = b & 1 ? (b >>> 1) ^ 0xedb88320 : b >>> 1;
    }
    return product >>> 0;
  };
  let power = 0x00800000; // x to the power of 8
  for (let n = length; n; n = Math.floor(n / 2)) {
    if (n % 2) first = times(power, first);
    power = times(power, power);
  }
  return (first ^ second) >>> 0;
}

// The beginning of each file, which may be written once more at the end: a part of a pack has its header there.
const ZIP_HEAD = 4096;

class Zip {
  // put(offset, bytes): a promise. It may take the bytes away.
  constructor(put) {
    this.put = put;
    this.files = [];
    this.end = 0;
  }

  start(name) {
    const path = new TextEncoder().encode(name);
    const file = { path, at: this.end, from: this.end + 30 + path.length, size: 0, head: new Uint8Array(ZIP_HEAD), rest: 0 };
    this.files.push(file);
    this.end = file.from;
    return file;
  }

  // In order, only the head can be written again. Only the last file can grow.
  async write(file, offset, bytes) {
    const grown = Math.max(file.size, offset + bytes.length);
    if (offset < ZIP_HEAD) file.head.set(bytes.subarray(0, ZIP_HEAD - offset), offset);
    const inRest = Math.max(offset, ZIP_HEAD);
    if (offset + bytes.length > ZIP_HEAD) {
      if (inRest !== Math.max(file.size, ZIP_HEAD) || file !== this.files.at(-1)) throw new Error("written out of order");
      file.rest = crc32(bytes.subarray(inRest - offset), file.rest);
    }
    file.size = grown;
    if (file === this.files.at(-1)) this.end = file.from + file.size;
    if (this.end > 0xff000000) throw new Error("the files are too big for a ZIP file");
    await this.put(file.from + offset, bytes);
  }

  async add(name, bytes) {
    await this.write(this.start(name), 0, bytes);
  }

  // What stands in front of each file, and the list at the end.
  async finish() {
    const list = [];
    for (const { path, at, size, head, rest } of this.files) {
      const crc = size > ZIP_HEAD ? crcTogether(crc32(head), rest, size - ZIP_HEAD) : crc32(head.subarray(0, size));
      // Version 2.0, names in UTF-8, not compressed, 1 January 1980.
      const about = [20, 0x800, 0, 0, 0x21];
      const front = new DataView(new ArrayBuffer(30));
      const entry = new DataView(new ArrayBuffer(46));
      front.setUint32(0, 0x504b0304);
      entry.setUint32(0, 0x504b0102);
      entry.setUint16(4, 20, true);
      for (const [view, from] of [[front, 4], [entry, 6]]) {
        about.forEach((value, i) => view.setUint16(from + 2 * i, value, true));
        [crc, size, size].forEach((value, i) => view.setUint32(from + 10 + 4 * i, value, true));
        view.setUint16(from + 22, path.length, true);
      }
      entry.setUint32(42, at, true);
      list.push(new Uint8Array(entry.buffer), path);
      await this.put(at, new Uint8Array([...new Uint8Array(front.buffer), ...path]));
    }
    const bytes = new Uint8Array(await new Blob(list).arrayBuffer());
    const end = new DataView(new ArrayBuffer(22));
    end.setUint32(0, 0x504b0506);
    [this.files.length, this.files.length].forEach((value, i) => end.setUint16(8 + 2 * i, value, true));
    end.setUint32(12, bytes.length, true);
    end.setUint32(16, this.end, true);
    const length = bytes.length;
    await this.put(this.end, bytes);
    await this.put(this.end + length, new Uint8Array(end.buffer));
  }
}

// Galaxy-Box alone, for a player who has the pack already. Small, so it is made in memory.
async function zipOfOwn() {
  const pieces = [];
  const zip = new Zip(async (offset, bytes) => void pieces.push({ offset, bytes }));
  for (const { name, bytes } of await ownFiles()) await zip.add(`${FOLDER_NAME}/${name}`, bytes);
  await zip.finish();
  return new Blob(pieces.sort((a, b) => a.offset - b.offset).map(({ bytes }) => bytes), { type: "application/octet-stream" });
}
