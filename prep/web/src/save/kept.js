// Safari and Firefox can't open a folder for a page. They keep the files in the page's own place on the disk, and the player saves
// each one from there: also a copy from disk to disk, so nothing big is ever in memory.

async function openKept(isImage) {
  const place = await Place.open(PLACES[1]);
  if (!place) throw new Problem(TAKEN);
  let count = 0;
  let urls = [];
  return {
    write(part, offset, bytes) {
      count = Math.max(count, part + 1);
      return place.write(fileName(isImage, part), offset, bytes);
    },
    async finish() {
      await place.finishWriting();
      const kept = [];
      for (let part = 0; part < count; part++) {
        const whole = await (await place.folder.getFileHandle(fileName(isImage, part))).getFile();
        // With a type that says nothing, no browser changes the name or opens the file.
        const url = URL.createObjectURL(whole.slice(0, whole.size, "application/octet-stream"));
        urls.push(url);
        kept.push({ name: fileName(isImage, part), size: whole.size, url });
      }
      return { files: kept };
    },
    async abandon() {
      urls.forEach((url) => URL.revokeObjectURL(url));
      urls = [];
      await place.close();
    },
  };
}
