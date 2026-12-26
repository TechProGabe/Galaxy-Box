// Saving the pack. The page uses only openSave() and what it gives back; how it's done is up to the files beside this.
//
// openSave(isImage) has to be called straight from a click, because the browser only then lets a page ask for a folder. It
// gives null if the player closed the window that asks, throws a Problem with a message for the player, or gives:
//
//   write(part, offset, bytes) a promise. Called one at a time; `bytes` is gone once it's done. Parts come in order, each
//                              from 0 to its end without gaps. After the last part, a little of each is written once more:
//                              its header, or the image's directory
//   finish()                   a promise of { folder } with its name, or { files: [{ name, size, url }] } for the
//                              player to save one by one
//   abandon()                  a promise. Removes whatever was saved so far. Also after a write or finish that failed, and
//                              after finish() if the player has no more use for the files at those addresses
//
// Until those last writes a part or an image starts with zeros, so an unfinished one is never taken for a good one.

// Data in each part, everywhere: files under 2 GB fit on every drive, and every browser can save one of that size.
const PART_BYTES = 1936 << 20;

const IMAGE_NAME = "Galaxy-Box.iso";

class Problem extends Error {}

const partName = (part) => `GALAXY.${part ? String(part).padStart(3, "0") : "GXP"}`;

const fileName = (isImage, part) => (isImage ? IMAGE_NAME : partName(part));

const savesToFolder = () => typeof showDirectoryPicker === "function";

function openSave(isImage) {
  return savesToFolder() ? openFolder(isImage) : openKept(isImage);
}

// Writes files into a folder of the browser's kind, the player's own or one that only the page sees.
class Files {
  constructor(folder, isImage) {
    this.folder = folder;
    this.isImage = isImage;
    this.parts = [];
  }

  async write(part, offset, bytes) {
    if (!this.parts[part]) {
      const file = await this.folder.getFileHandle(fileName(this.isImage, part), { create: true });
      this.parts[part] = { file };
      this.parts[part].stream = await file.createWritable();
    }
    await this.parts[part].stream.write({ type: "write", position: offset, data: bytes });
  }

  // The browser writes to a file of its own and puts it in place here; until then ours is empty. The first part comes last:
  // whatever happens in between, GALAXY.GXP has something in it only if the pack is whole.
  async close() {
    for (const part of this.parts.toReversed()) {
      await part.stream.close();
      part.stream = null;
    }
  }

  async abandon() {
    for (const [part, { stream }] of this.parts.entries()) {
      await stream?.abort().catch(() => {});
      await this.folder.removeEntry(fileName(this.isImage, part)).catch(() => {});
    }
  }
}
