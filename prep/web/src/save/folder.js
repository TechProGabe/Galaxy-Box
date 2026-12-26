// Chrome and Edge: straight into a folder that the player picks. Nothing stays in memory.

class FolderFiles {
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

async function openFolder(isImage) {
  let folder;
  try {
    folder = await showDirectoryPicker({ id: "galaxy-box", mode: "readwrite" });
  } catch (e) {
    if (e.name === "AbortError") return null;
    throw new Problem(`The browser couldn't open that folder (${e.message}). Pick another one.`);
  }
  // Parts left over from another pack would sit beside the new ones.
  const there = [];
  for await (const [name, handle] of folder.entries()) {
    const isOurs = isImage ? name.toLowerCase() === IMAGE_NAME.toLowerCase() : /^galaxy\.(gxp|\d{3})$/i.test(name);
    // An empty one is what a browser that was closed leaves behind. Nothing is lost if it's written over.
    if (isOurs && (handle.kind !== "file" || (await handle.getFile()).size)) there.push(name);
  }
  if (there.length) {
    const [first] = there.sort().reverse();
    const what = isImage ? `an image (${first})`
      : /gxp$/i.test(first) ? `a pack (${first})` : `part of an unfinished pack (${there.reverse().join(", ")})`;
    throw new Problem(`The folder ${folder.name} already holds ${what}. Remove it first, or pick another folder.`);
  }

  const files = new FolderFiles(folder, isImage);
  return {
    write: (...what) => files.write(...what),
    async finish() {
      await files.close();
      return { folder: folder.name };
    },
    abandon: () => files.abandon(),
  };
}
