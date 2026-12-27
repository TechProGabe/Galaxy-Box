// Safari and Firefox can't open a folder for a page. They keep the result in the page's own place on the disk, and the player saves it
// from there: also a copy from disk to disk, so nothing big is ever in memory.

async function openKept(isImage) {
  const place = await Place.open(PLACES[1]);
  if (!place) throw new Problem(TAKEN);
  const name = isImage ? IMAGE_NAME : ZIP_NAME;
  const put = (offset, bytes) => place.write(name, offset, bytes);
  const zip = new Zip(put);
  const parts = [];
  let url;
  return {
    write(part, offset, bytes) {
      if (isImage) return put(offset, bytes);
      parts[part] ??= zip.start(`${FOLDER_NAME}/${partName(part)}`);
      return zip.write(parts[part], offset, bytes);
    },
    async finish() {
      if (!isImage) {
        for (const own of await ownFiles()) await zip.add(`${FOLDER_NAME}/${own.name}`, own.bytes);
        await zip.finish();
      }
      await place.finishWriting();
      const whole = await (await place.folder.getFileHandle(name)).getFile();
      // With a type that says nothing, no browser changes the name or opens the file.
      url = URL.createObjectURL(whole.slice(0, whole.size, "application/octet-stream"));
      return { files: [{ name, size: whole.size, url }] };
    },
    async abandon() {
      if (url) URL.revokeObjectURL(url);
      await place.close();
    },
  };
}
