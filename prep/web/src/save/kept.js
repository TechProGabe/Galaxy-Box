// Safari and Firefox can't open a folder for a page. They keep the files in the page's own place on the disk, and the player saves
// each one from there: also a copy from disk to disk, so nothing big is ever in memory.

async function openKept(isImage) {
  const place = await Place.open(PLACES[1]);
  if (!place) throw new Problem(TAKEN);
  const files = new Files(place.folder, isImage);
  let urls = [];
  return {
    write: (...what) => files.write(...what),
    async finish() {
      await files.close();
      const kept = [];
      for (const [part, { file }] of files.parts.entries()) {
        const whole = await file.getFile();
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
      await files.abandon();
      await place.close();
    },
  };
}
