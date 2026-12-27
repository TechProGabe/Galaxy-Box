// Saving the result. The page uses only openSave() and what it gives back; how it's done is up to the files beside this.
//
// openSave(isImage) has to be called straight from a click, because the browser only then lets a page ask for a place. It
// gives null if the player closed the window that asks, throws a Problem with a message for the player, or gives:
//
//   write(part, offset, bytes) a promise. Called one at a time; `bytes` is gone once it's done. Parts come in order, each
//                              from 0 to its end without gaps. After the last part, a little of each is written once more:
//                              its header, or the image's directory
//   finish()                   a promise of { folder, name }, what was made and where, or { files: [{ name, size, url }] } for the
//                              player to save
//   abandon()                  a promise. Removes whatever was saved so far. Also after a write or finish that failed, and
//                              after finish() if the player has no more use for the files at those addresses
//
// What it makes: an Xbox ISO, or a folder "Galaxy-Box" with everything that goes to the Xbox: the pack and Galaxy-Box itself. A
// browser that can't open a folder makes a ZIP file with that folder in it.
//
// Until those last writes a part or an image starts with zeros, so an unfinished one is never taken for a good one.

// Data in each part, everywhere: files under 2 GB fit on every drive of an Xbox.
const PART_BYTES = 1936 << 20;

const IMAGE_NAME = "Galaxy-Box.iso";
const ZIP_NAME = `${FOLDER_NAME}.zip`;

class Problem extends Error {}

const partName = (part) => `GALAXY.${part ? String(part).padStart(3, "0") : "GXP"}`;

const savesToFolder = () => typeof showDirectoryPicker === "function";

function openSave(isImage) {
  if (!savesToFolder()) return openKept(isImage);
  return isImage ? openImage() : openFolder();
}
