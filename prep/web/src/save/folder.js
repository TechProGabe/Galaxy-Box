// Chrome and Edge: straight into a folder that the player picks. Nothing stays in memory.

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

  const files = new Files(folder, isImage);
  return {
    write: (...what) => files.write(...what),
    async finish() {
      await files.close();
      return { folder: folder.name };
    },
    abandon: () => files.abandon(),
  };
}
