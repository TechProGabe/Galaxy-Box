// Galaxy-Box itself: the files that go to the Xbox beside the pack. tools/package.py has them put into the page that players get
// (prep/web/build.py --own). A page built without them makes the pack alone.

const FOLDER_NAME = "Galaxy-Box";

const ownElements = () => [...document.querySelectorAll("script[data-own]")];

const hasOwn = () => ownElements().length > 0;

function fromBase64(text) {
  const bytes = new Uint8Array(Math.floor((text.length * 3) / 4) - (text.endsWith("==") ? 2 : text.endsWith("=") ? 1 : 0));
  const PIECE = 1 << 20; // a multiple of 4 letters
  for (let from = 0, to = 0; from < text.length; from += PIECE) {
    const some = atob(text.slice(from, from + PIECE));
    for (let i = 0; i < some.length; i++) bytes[to++] = some.charCodeAt(i);
  }
  return bytes;
}

// [{ name, bytes }], default.xbe first. A name can have a folder in it. Made anew every time: whoever gets them may give them away.
const ownFiles = () => ownElements().map((e) => ({ name: e.dataset.own, bytes: fromBase64(e.textContent) }));

// An Xbox ISO has one folder, and only what the console reads.
const ownForImage = () => ownFiles().filter(({ name }) => /^[^/]+\.(xbe|gxm)$/i.test(name));
