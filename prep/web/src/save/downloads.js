// Browsers without a folder picker: the parts are kept by the browser until the player saves each one.

// Written again at the end, so not put away with the rest.
const HEADER = 4096;

function openDownloads() {
  const parts = [];
  let urls = [];
  return {
    // Small enough that no browser refuses one.
    partBytes: 512 << 20,
    async write(part, offset, bytes) {
      const p = (parts[part] ??= { header: null, rest: [], size: 0 });
      if (offset === 0 && p.header) {
        p.header = bytes.slice();
        return;
      }
      if (offset !== p.size) throw new Error("the pack was written out of order");
      p.size += bytes.length;
      if (offset === 0) {
        p.header = bytes.slice(0, HEADER);
        bytes = bytes.subarray(HEADER);
      }
      p.rest.push(new Blob([bytes]));
    },
    async finish() {
      const files = parts.map(({ header, rest, size }, part) => {
        const url = URL.createObjectURL(new Blob([header, ...rest]));
        urls.push(url);
        return { name: partName(part), size, url };
      });
      parts.length = 0;
      return { files };
    },
    async abandon() {
      parts.length = 0;
      urls.forEach((url) => URL.revokeObjectURL(url));
      urls = [];
    },
  };
}
