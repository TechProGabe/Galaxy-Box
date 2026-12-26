// What the player dropped or picked: { image } for one file, { files, paths } for a folder, and maybe { key }.

// No disc image is this small, and no key file is bigger.
const KEY_LIMIT = 4096;

function sortOut(found) {
  if (!found.length) throw new Problem("There were no files in that. Drop in a disc image, or the folder of an extracted disc.");
  if (found.some(({ path }) => path.includes("/"))) {
    return { files: found.map((f) => f.file), paths: found.map((f) => f.path) };
  }
  const small = found.filter((f) => f.file.size <= KEY_LIMIT);
  const images = found.filter((f) => f.file.size > KEY_LIMIT);
  if (images.length === 1 && small.length <= 1) return { image: images[0].file, key: small[0]?.file };
  if (found.length === 1) return { image: small[0].file, maybeKey: true };
  throw new Problem(`That was ${found.length} files. Drop in one disc image, or the whole folder of an extracted disc.`);
}

function fromInput(input) {
  const found = [...input.files].map((file) => ({ path: file.webkitRelativePath || file.name, file }));
  // So that choosing the same file again counts as a change.
  input.value = "";
  return sortOut(found);
}

async function walkHandle(handle, prefix, found) {
  if (handle.kind === "file") {
    found.push({ path: prefix + handle.name, file: await handle.getFile() });
    return;
  }
  for await (const inside of handle.values()) await walkHandle(inside, `${prefix}${handle.name}/`, found);
}

async function walkEntry(entry, prefix, found) {
  if (entry.isFile) {
    found.push({ path: prefix + entry.name, file: await new Promise((good, bad) => entry.file(good, bad)) });
    return;
  }
  const reader = entry.createReader();
  // Gives some of them at a time, and none when it is done.
  for (;;) {
    const some = await new Promise((good, bad) => reader.readEntries(good, bad));
    if (!some.length) return;
    for (const inside of some) await walkEntry(inside, `${prefix}${entry.name}/`, found);
  }
}

async function fromDrop(transfer) {
  // All of this has to be asked for before the first wait: afterwards the browser has emptied it.
  const items = [...transfer.items].filter((item) => item.kind === "file");
  const asked = items.map((item) => {
    const entry = item.webkitGetAsEntry?.();
    const folder = entry?.isDirectory;
    return { file: item.getAsFile(), entry, folder, handle: folder && item.getAsFileSystemHandle?.().catch(() => null) };
  });
  const found = [];
  try {
    for (const { file, entry, folder, handle } of asked) {
      if (!folder) {
        if (file) found.push({ path: file.name, file });
        continue;
      }
      // Chrome doesn't let a page opened from a file read a folder through its entry, only through its handle.
      const opened = await handle;
      if (opened) await walkHandle(opened, "", found);
      else await walkEntry(entry, "", found);
    }
  } catch (e) {
    throw new Problem(`The browser couldn't read that folder (${e.message}). Use the "Choose a folder" button instead.`);
  }
  return sortOut(found);
}
