// Saving the pack. The page uses only openSave() and what it gives back; how it's done is up to the files beside this.
//
// openSave() has to be called straight from a click, because the browser only then lets a page ask for a folder. It gives
// null if the player closed the window that asks, throws a Problem with a message for the player, or gives:
//
//   partBytes                  data in each part: a multiple of 1 MiB, up to 1936 MiB. Doesn't change the root hash
//   write(part, offset, bytes) a promise. Called one at a time; `bytes` is gone once it's done. Parts come in order, each
//                              from 0 to its end without gaps, the first write at least 4096 bytes. After the last part,
//                              the 4096 bytes at offset 0 of each once more: its header
//   finish()                   a promise of { folder } with its name, or { files: [{ name, size, url }] } for the
//                              player to save one by one
//   abandon()                  a promise. Removes whatever was saved so far. Also after a write or finish that failed
//
// Until that last header a part starts with zeros, so an unfinished pack is never taken for a good one.

class Problem extends Error {}

const partName = (part) => `GALAXY.${part ? String(part).padStart(3, "0") : "GXP"}`;

const savesToFolder = () => typeof showDirectoryPicker === "function";

function openSave() {
  return savesToFolder() ? openFolder() : openDownloads();
}
