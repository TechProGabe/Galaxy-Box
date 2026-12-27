// Chrome and Edge: straight to where the player says. Nothing stays in memory.

// The browser's own window starts here, and pressing its button at once is right. In the folders that everybody would take first it
// isn't: these browsers let no page into Desktop, Documents or Downloads themselves, only into folders inside them.
const START = { id: "galaxy-box", startIn: "videos" };

// Null if the player closed the window, or said no to the question whether the page may save there.
async function ask(picker, options) {
  try {
    return await picker({ ...START, ...options });
  } catch (e) {
    if (e.name === "AbortError") return null;
    throw new Problem(`The browser couldn't save there (${e.message}). Pick another folder.`);
  }
}

// A new folder for this pack alone, so nothing of the player's is ever in the way: "Galaxy-Box", or with a number behind it.
async function newFolder(parent) {
  for (let n = 1; ; n++) {
    const name = n === 1 ? FOLDER_NAME : `${FOLDER_NAME} ${n}`;
    try {
      const there = await parent.getDirectoryHandle(name);
      if ((await there.keys().next()).done) return there;
    } catch (e) {
      if (e.name === "NotFoundError") return parent.getDirectoryHandle(name, { create: true });
      if (e.name !== "TypeMismatchError") throw e; // that would be a file with this name
    }
  }
}

async function openFolder() {
  const parent = await ask(showDirectoryPicker, { mode: "readwrite" });
  if (!parent) return null;
  let folder;
  try {
    folder = await newFolder(parent);
  } catch (e) {
    throw new Problem(`The browser couldn't make a folder in ${parent.name} (${e.message}). Pick another one.`);
  }
  const parts = [];
  const made = new Set();
  const create = async (inside, name) => {
    const file = await inside.getFileHandle(name, { create: true });
    return file.createWritable();
  };
  return {
    async write(part, offset, bytes) {
      if (!parts[part]) {
        made.add(partName(part));
        parts[part] = await create(folder, partName(part));
      }
      await parts[part].write({ type: "write", position: offset, data: bytes });
    },
    // The browser writes to a file of its own and puts it in place when it is closed; until then ours is empty. The first part comes
    // last: whatever happens in between, GALAXY.GXP has something in it only if everything is there.
    async finish() {
      for (const { name, bytes } of await ownFiles()) {
        const path = name.split("/");
        made.add(path[0]);
        let inside = folder;
        for (const step of path.slice(0, -1)) inside = await inside.getDirectoryHandle(step, { create: true });
        const stream = await create(inside, path.at(-1));
        await stream.write(bytes);
        await stream.close();
      }
      while (parts.length) {
        await parts.at(-1).close();
        parts.pop();
      }
      return { folder: parent.name, name: folder.name };
    },
    async abandon() {
      for (const stream of parts) await stream?.abort().catch(() => {});
      for (const name of made) await folder.removeEntry(name, { recursive: true }).catch(() => {});
      // Not if the player has put something into it.
      await parent.removeEntry(folder.name).catch(() => {});
    },
  };
}

// One file: a window with a name in it and a button "Save". The browser itself asks before it writes over another one.
async function openImage() {
  const file = await ask(showSaveFilePicker, { suggestedName: IMAGE_NAME });
  if (!file) return null;
  let stream;
  try {
    stream = await file.createWritable();
  } catch (e) {
    throw new Problem(`The browser couldn't save there (${e.message}). Pick another folder.`);
  }
  return {
    write: (_, offset, bytes) => stream.write({ type: "write", position: offset, data: bytes }),
    async finish() {
      await stream.close();
      return { folder: "", name: file.name };
    },
    async abandon() {
      await stream.abort().catch(() => {});
      // Empty, unless there was one before, which stays as it was.
      if (!(await file.getFile().catch(() => ({ size: 1 }))).size) await file.remove?.().catch(() => {});
    },
  };
}
