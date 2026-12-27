// Galaxy-Box itself: the files that go to the Xbox beside the pack. tools/package.py has them put into the page that players download
// (prep/web/build.py --own). On the website they lie beside the page (--site), and are loaded only when somebody needs them. A page built
// without them makes the pack alone.

const FOLDER_NAME = "Galaxy-Box";
// The game looks for it at every start (src/port/settings.cpp). What is in it doesn't matter.
const DEBUG_FILE = "debugmode.txt";
const DEBUG_TEXT = "While this file is beside default.xbe, Galaxy-Box starts with Debug mode on.\r\nX and Y together at the title open the list of all stages. Delete this file to turn it off.\r\n";

const ownElements = () => [...document.querySelectorAll("script[data-own]")];
// On the website: [{ name, at, sha256 }]. Else null.
const ownBeside = () => JSON.parse(embedded("own-list"));

const hasOwn = () => ownElements().length > 0 || !!ownBeside();

function fromBase64(text) {
  const bytes = new Uint8Array(Math.floor((text.length * 3) / 4) - (text.endsWith("==") ? 2 : text.endsWith("=") ? 1 : 0));
  const PIECE = 1 << 20; // a multiple of 4 letters
  for (let from = 0, to = 0; from < text.length; from += PIECE) {
    const some = atob(text.slice(from, from + PIECE));
    for (let i = 0; i < some.length; i++) bytes[to++] = some.charCodeAt(i);
  }
  return bytes;
}

async function loadOne({ name, at, sha256 }) {
  const answer = await fetch(at);
  if (!answer.ok) throw new Error(`answer ${answer.status}`);
  const bytes = new Uint8Array(await new Response(answer.body.pipeThrough(new DecompressionStream("gzip"))).arrayBuffer());
  const hash = [...new Uint8Array(await crypto.subtle.digest("SHA-256", bytes))].map((b) => b.toString(16).padStart(2, "0")).join("");
  if (hash !== sha256) throw new Error("other bytes than expected");
  return { name, bytes };
}

// Loads them, once. After a failure it can be asked again.
function loadOwn() {
  const beside = ownBeside();
  if (!beside) return Promise.resolve(null);
  return (loadOwn.once ??= Promise.all(beside.map(loadOne)).catch((e) => {
    loadOwn.once = undefined;
    throw new Problem(`Galaxy-Box itself couldn't be loaded (${e.message}). Check your internet connection, then press the button again. If that doesn't help, reload this page.`);
  }));
}

// [{ name, bytes }], default.xbe first. A name can have a folder in it. Made anew every time: whoever gets them may give them away.
async function ownFiles() {
  const files =
    (await loadOwn())?.map(({ name, bytes }) => ({ name, bytes: bytes.slice() })) ??
    ownElements().map((e) => ({ name: e.dataset.own, bytes: fromBase64(e.textContent) }));
  if (files.length && $("debug-mode").checked) files.push({ name: DEBUG_FILE, bytes: new TextEncoder().encode(DEBUG_TEXT) });
  return files;
}

// An Xbox ISO has one folder, and only what the console reads.
const ownForImage = async () => (await ownFiles()).filter(({ name }) => /^[^/]+\.(xbe|gxm)$/i.test(name) || name === DEBUG_FILE);
