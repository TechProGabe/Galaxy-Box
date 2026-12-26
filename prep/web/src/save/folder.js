// Chrome and Edge: straight into a folder that the player picks. Nothing stays in memory.

async function openFolder() {
  let folder;
  try {
    folder = await showDirectoryPicker({ id: "galaxy-box", mode: "readwrite" });
  } catch (e) {
    if (e.name === "AbortError") return null;
    throw new Problem(`The browser couldn't open that folder (${e.message}). Pick another one.`);
  }
  for await (const name of folder.keys()) {
    // Parts left over from another pack would sit beside the new ones.
    if (/^galaxy\.(gxp|\d{3})$/i.test(name)) {
      throw new Problem(`The folder ${folder.name} already holds a pack (${name}). Remove it first, or pick another folder.`);
    }
  }

  const parts = [];
  return {
    partBytes: 1936 << 20,
    async write(part, offset, bytes) {
      if (!parts[part]) {
        const file = await folder.getFileHandle(partName(part), { create: true });
        parts[part] = { file };
        parts[part].stream = await file.createWritable();
      }
      await parts[part].stream.write({ type: "write", position: offset, data: bytes });
    },
    async finish() {
      // The browser writes to a file of its own and puts it in place here.
      for (const { stream } of parts) await stream.close();
      return { folder: folder.name };
    },
    async abandon() {
      for (const [part, { stream }] of parts.entries()) {
        await stream?.abort().catch(() => {});
        await folder.removeEntry(partName(part)).catch(() => {});
      }
    },
  };
}
