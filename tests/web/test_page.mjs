// The built page in a real browser, opened as a file, with made-up discs.
//
//   python3 tests/web/run.py            builds everything this needs, then runs it
//
// GXB_PAGE, GXB_DISCS, GXB_OWN and GXB_PREP say where the page, the discs of discs.rs, the made-up Galaxy-Box in the page, the same page as a website and gxprep are.

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { once } from "node:events";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, realpathSync, rmSync, writeFileSync } from "node:fs";
import { createServer } from "node:http";
import { tmpdir } from "node:os";
import { dirname, join, relative, sep } from "node:path";
import { after, before, test } from "node:test";
import { pathToFileURL } from "node:url";
import { crc32 } from "node:zlib";
import { chromium, devices, firefox, webkit } from "playwright-core";

const { GXB_PAGE, GXB_DISCS, GXB_OWN, GXB_PREP, GXB_SHOTS, GXB_SITE } = process.env;
const disc = (name) => join(GXB_DISCS, name);
// Firefox doesn't start with a profile behind a link, as /var is on a Mac.
const work = mkdtempSync(join(realpathSync(tmpdir()), "gxb-page-"));

let browser, testPage, smallParts, withProgram, packOnly, sitePage;
// Galaxy-Box itself, as the page has it, by name.
const own = {};
for (const e of readdirSync(GXB_OWN, { recursive: true, withFileTypes: true })) {
  if (!e.isFile()) continue;
  const path = join(e.parentPath, e.name);
  own[relative(GXB_OWN, path).split(sep).join("/")] = readFileSync(path);
}
// What gxprep makes of the same files, by MiB of data in a part.
const expected = {};

// Changes the one line that makes a page take a made-up disc. Everything else stays as players get it.
function makeTestPage(html, name, more = "") {
  const pieces = html.split('id="test-dol">null<');
  assert.equal(pieces.length, 2);
  const path = join(work, name);
  writeFileSync(path, pieces.join(`id="test-dol">"${readFileSync(disc("dol.sha1"), "utf8")}${more}"<`));
  return path;
}

// Parts of 1 MiB, so that a small disc makes several. This changes the script, so the policy needs its new hash.
function withSmallParts(html) {
  const [, before, script] = /^([^]*<script>)([^]*)<\/script>/.exec(html);
  const changed = script.replace(/PART_BYTES = \d+ << 20/, "PART_BYTES = 1 << 20");
  assert.notEqual(changed, script);
  const hash = (text) => `sha256-${createHash("sha256").update(text).digest("base64")}`;
  assert.ok(before.includes(hash(script)));
  return before.replace(hash(script), hash(changed)) + changed + html.slice(before.length + script.length);
}

function gxprep(mib) {
  const out = join(work, `pack ${mib}`);
  const said = execFileSync(GXB_PREP, ["pack", "--part-mib", String(mib), disc("files"), out], { encoding: "utf8" });
  assert.match(said, /^1 files left out on purpose:\r?\n  opening\.bnr: /m);
  const files = readdirSync(out).sort().map((name) => [name, readFileSync(join(out, name))]);
  expected[mib] = { files: Object.fromEntries(files), root: /^root (\w{40})$/m.exec(said)[1] };
}

// The dumps themselves, by gxprep: the pack of their files.
function gxprepOfDumps() {
  for (const [name, more] of [["disc.rvz", []], ["disc.iso", ["--key", disc("test.key")]], ["extracted", []]]) {
    const out = join(work, `gxprep's pack of ${name}`);
    execFileSync(GXB_PREP, ["pack", "--unchecked", ...more, "--part-mib", "1", disc(name), out]);
    samePack(Object.fromEntries(readdirSync(out).map((part) => [part, readFileSync(join(out, part))])), 1);
  }
}

before(async () => {
  const html = readFileSync(GXB_PAGE, "utf8");
  testPage = makeTestPage(html, "test page.html");
  smallParts = makeTestPage(withSmallParts(html), "small parts.html");
  withProgram = makeTestPage(html, "with program.html", "01");
  packOnly = makeTestPage(html.replace(/<script type="text\/plain" data-own=[^>]*>[^<]*<\/script>/g, ""), "pack only.html");
  sitePage = readFileSync(makeTestPage(withSmallParts(readFileSync(join(GXB_SITE, "index.html"), "utf8")), "site.html"));
  [1, 1936].forEach(gxprep);
  assert.ok(Object.keys(expected[1].files).length > 2);
  browser = await chromium.launch();
});

test("gxprep makes the same pack of a dump as of its files", gxprepOfDumps);

after(async () => {
  await browser?.close();
  rmSync(work, { recursive: true, force: true });
});

// Opens the page and fails the test on any request or console message, whichever test it is.
function onPage(name, { path = () => testPage, context: options = {}, init, complains = false } = {}, body) {
  test(name, { timeout: 120_000 }, async () => {
    const context = await browser.newContext({ acceptDownloads: true, ...options });
    const requests = [], problems = [];
    const address = pathToFileURL(path()).href;
    // The page itself, and what it makes in its own memory.
    context.on("request", (r) => r.url() !== address && !/^(blob|data):/.test(r.url()) && requests.push(r.url()));
    context.on("console", (m) => problems.push(`${m.type()}: ${m.text()}`));
    context.on("weberror", (e) => problems.push(String(e.error())));
    if (init) await context.addInitScript(init);
    const page = await context.newPage();
    page.setDefaultTimeout(60_000);
    try {
      await page.goto(address);
      await body(page);
      if (complains) return;
      assert.deepEqual(requests, []);
      assert.deepEqual(problems, []);
    } finally {
      await context.close();
    }
  });
}

// Folders in memory in place of the browser's own windows, which a test can't click. Same calls, same rules. window.saved has the files by path.
function fakePicker() {
  const files = (window.saved = new Map());
  const folders = new Set([""]);
  const error = (name) => new DOMException(name, name);
  const inside = (path) => (path ? `${path}/` : "");
  const fileAt = (path) => ({
    kind: "file",
    name: path.split("/").at(-1),
    getFile: async () => new File([files.get(path)], "x"),
    remove: async () => void files.delete(path),
    async createWritable() {
      let bytes = new Uint8Array(0);
      return {
        async write(what) {
          const { type, position, data } = what instanceof Uint8Array ? { type: "write", position: 0, data: what } : what;
          if (type !== "write") throw new Error(type);
          if (window.failAt !== undefined && position >= window.failAt) throw new Error("The disk is full");
          if (position > bytes.length) throw new Error("a gap");
          if (position + data.length > bytes.length) {
            const more = new Uint8Array(position + data.length);
            more.set(bytes);
            bytes = more;
          }
          bytes.set(data, position);
        },
        async close() {
          files.set(path, bytes);
        },
        async abort() {},
      };
    },
  });
  const folderAt = (path, name) => ({
    kind: "directory",
    name,
    async *keys() {
      const all = [...files.keys(), ...folders].filter((p) => p && p.startsWith(inside(path)) && p !== path);
      yield* new Set(all.map((p) => p.slice(inside(path).length).split("/")[0]));
    },
    async getDirectoryHandle(name, { create } = {}) {
      const its = inside(path) + name;
      if (files.has(its)) throw error("TypeMismatchError");
      const isThere = folders.has(its) || [...files.keys()].some((p) => p.startsWith(`${its}/`));
      if (!isThere && !create) throw error("NotFoundError");
      folders.add(its);
      return folderAt(its, name);
    },
    async getFileHandle(name) {
      const its = inside(path) + name;
      if (!files.has(its)) files.set(its, new Uint8Array());
      return fileAt(its);
    },
    async removeEntry(name, { recursive } = {}) {
      const its = inside(path) + name;
      const below = [...files.keys(), ...folders].filter((p) => p.startsWith(`${its}/`));
      if (below.length && !recursive) throw error("InvalidModificationError");
      for (const p of [its, ...below]) files.delete(p), folders.delete(p);
    },
  });
  window.showDirectoryPicker = async (options) => {
    window.asked = options;
    if (window.saysNo) throw error("AbortError");
    return folderAt("", "My files");
  };
  window.showSaveFilePicker = async ({ suggestedName }) => {
    if (window.saysNo) throw error("AbortError");
    return folderAt("").getFileHandle(suggestedName);
  };
}

const asImage = (page) => page.getByLabel("One Xbox ISO file").check();

// The files of an Xbox ISO without folders.
function insideImage(image) {
  const magic = "MICROSOFT*XBOX*MEDIA";
  const volume = image.subarray(32 * 2048, 33 * 2048);
  assert.ok(volume.toString("latin1").startsWith(magic) && volume.toString("latin1").endsWith(magic));
  assert.equal(image.length % 65536, 0);
  const root = volume.readUInt32LE(20) * 2048;
  const table = image.subarray(root, root + volume.readUInt32LE(24));
  const files = {};
  for (let at = 0; table[at + 13] !== 0xff; ) {
    const length = table[at + 13];
    const start = table.readUInt32LE(at + 4) * 2048;
    files[table.toString("latin1", at + 14, at + 14 + length)] = image.subarray(start, start + table.readUInt32LE(at + 8));
    at += (14 + length + 3) & ~3;
  }
  return files;
}

function sameImage(image, mib) {
  const { "default.xbe": xbe, "LOADING.GXM": song, ...pack } = insideImage(image);
  assert.ok(own["default.xbe"].equals(xbe));
  assert.ok(own["LOADING.GXM"].equals(song));
  samePack(pack, mib);
}

const heading = (page, text) => page.getByRole("heading", { name: text, level: 2 }).waitFor();
const good = (page) => heading(page, "Your copy is good");
const problem = (page) => page.locator("#problem-text").textContent();

// The files of a ZIP file, read from its list at the end as any program does.
function insideZip(zip) {
  const end = zip.length - 22;
  assert.equal(zip.readUInt32LE(end), 0x06054b50);
  const files = {};
  let at = zip.readUInt32LE(end + 16);
  assert.equal(at + zip.readUInt32LE(end + 12), end);
  for (let n = zip.readUInt16LE(end + 10); n; n--) {
    assert.equal(zip.readUInt32LE(at), 0x02014b50);
    const length = zip.readUInt16LE(at + 28), front = zip.readUInt32LE(at + 42), size = zip.readUInt32LE(at + 24);
    const name = zip.toString("utf8", at + 46, at + 46 + length);
    // The same in front of the file as in the list.
    assert.equal(zip.readUInt32LE(front), 0x04034b50);
    assert.ok(zip.subarray(front + 4, front + 30).equals(zip.subarray(at + 6, at + 32)), name);
    assert.equal(zip.toString("utf8", front + 30, front + 30 + length), name);
    files[name] = zip.subarray(front + 30 + length, front + 30 + length + size);
    assert.equal(zip.readUInt32LE(at + 16), crc32(files[name]), name);
    at += 46 + length;
  }
  return files;
}

// The folder that goes to the Xbox: Galaxy-Box itself and the pack.
function sameFolder(got, mib, folder = "Galaxy-Box") {
  const pack = {};
  const left = new Set(Object.keys(own));
  for (const [path, bytes] of Object.entries(got)) {
    assert.ok(path.startsWith(`${folder}/`), path);
    const name = path.slice(folder.length + 1);
    if (left.delete(name)) assert.ok(own[name].equals(bytes), name);
    else pack[name] = bytes;
  }
  assert.deepEqual([...left], []);
  samePack(pack, mib);
}

async function downloads(page) {
  const got = {};
  for (const link of await page.locator("#downloads a").all()) {
    const [download] = await Promise.all([page.waitForEvent("download"), link.click()]);
    got[download.suggestedFilename()] = readFileSync(await download.path());
  }
  return got;
}

function samePack(got, mib) {
  const { files } = expected[mib];
  assert.deepEqual(Object.keys(got).sort(), Object.keys(files).sort());
  for (const [name, bytes] of Object.entries(files)) assert.ok(bytes.equals(got[name]), `${name} differs from gxprep's`);
}

const start = (page) => page.locator("#build").click();

async function build(page, title = "Your files are ready") {
  await start(page);
  await heading(page, title);
  assert.equal(await page.locator("#root").textContent(), expected[1].root);
  assert.equal(await page.locator("#skipped").textContent(), "Left out on purpose, because only the Wii uses them: opening.bnr (1 in all).");
}

const inputs = {
  RVZ: async (page) => page.locator("#file").setInputFiles(disc("disc.rvz")),
  "ISO and key file": async (page) => page.locator("#file").setInputFiles([disc("disc.iso"), disc("test.key")]),
  "extracted folder": async (page) => page.locator("#folder").setInputFiles(disc("extracted")),
};

for (const [name, choose] of Object.entries(inputs)) {
  onPage(`${name} becomes a folder with the pack gxprep makes`, { path: () => smallParts, init: fakePicker }, async (page) => {
    await choose(page);
    await good(page);
    await build(page);
    sameFolder(await savedFiles(page), 1);
  });
}

async function savedFiles(page) {
  const got = {};
  for (const name of await page.evaluate(() => [...saved.keys()])) {
    const text = await page.evaluate((n) => btoa(Array.from(saved.get(n), (c) => String.fromCharCode(c)).join("")), name);
    got[name] = Buffer.from(text, "base64");
  }
  return got;
}

onPage("an Xbox ISO with Galaxy-Box and the pack", { path: () => smallParts, init: fakePicker }, async (page) => {
  await inputs.RVZ(page);
  await good(page);
  await asImage(page);
  await build(page, "Your Xbox ISO is ready");
  const { "Galaxy-Box.iso": image, ...more } = await savedFiles(page);
  assert.deepEqual(more, {});
  sameImage(image, 1);
});

onPage("each time a folder of its own, and nothing of the player's is touched", { init: fakePicker }, async (page) => {
  await page.evaluate(() => (saved.set("Galaxy-Box", new Uint8Array(5)), saved.set("Galaxy-Box 2/mine.txt", new Uint8Array(5))));
  await inputs.RVZ(page);
  await good(page);
  await build(page);
  assert.equal(await page.locator("#done-text").textContent(), 'Look in the folder "My files": there is a new folder "Galaxy-Box 3" in it, with everything the Xbox needs.');
  // The window has to open where pressing its button at once is right: these browsers refuse Desktop, Documents and Downloads.
  assert.equal(await page.evaluate(() => asked.startIn), "videos");
  const { "Galaxy-Box": file, "Galaxy-Box 2/mine.txt": mine, ...made } = await savedFiles(page);
  assert.deepEqual([file.length, mine.length], [5, 5]);
  sameFolder(made, 1936, "Galaxy-Box 3");
});

onPage("no folder, or no to the browser's question: says what to do, and nothing is lost", { init: fakePicker }, async (page) => {
  await inputs.RVZ(page);
  await good(page);
  await page.evaluate(() => (window.saysNo = true));
  await start(page);
  await page.getByText("Nothing was started. Press the button again").waitFor();
  await page.evaluate(() => (window.saysNo = false));
  await build(page);
});

onPage("only the new version of Galaxy-Box", {}, async (page) => {
  await page.getByText("only want the new version").click();
  const waiting = page.waitForEvent("download");
  await page.getByRole("button", { name: "Save the new version" }).click();
  const download = await waiting;
  assert.equal(download.suggestedFilename(), "Galaxy-Box update.zip");
  const files = insideZip(readFileSync(await download.path()));
  assert.deepEqual(Object.keys(files).sort(), Object.keys(own).map((name) => `Galaxy-Box/${name}`).sort());
  for (const [name, bytes] of Object.entries(own)) assert.ok(bytes.equals(files[`Galaxy-Box/${name}`]), name);
});

onPage("without Galaxy-Box in the page: the pack alone, and it says so", { path: () => packOnly, init: fakePicker }, async (page) => {
  await page.getByText("This page was built without Galaxy-Box itself.").waitFor();
  assert.ok(await page.getByText("only want the new version").isHidden());
  await inputs.RVZ(page);
  await good(page);
  assert.ok(await page.getByLabel("One Xbox ISO file").isHidden());
  await build(page);
  const files = await savedFiles(page);
  samePack(Object.fromEntries(Object.entries(files).map(([path, bytes]) => [path.replace("Galaxy-Box/", ""), bytes])), 1936);
});

// The website: a server that only looks into a folder, and an address with a folder in it, as GitHub's has.
async function serve(body) {
  const site = { asked: [], broken: null, complains: false };
  const server = createServer(({ url, method }, answer) => {
    site.asked.push(url);
    const name = /^\/galaxy-box\/((?:files\/[0-9a-f]+\.gz)?)$/.exec(url)?.[1];
    if (name === "") return answer.writeHead(200, { "Content-Type": "text/html; charset=utf-8" }).end(sitePage);
    if (method !== "GET" || !name || site.broken === "gone" || !existsSync(join(GXB_SITE, name))) return answer.writeHead(404).end();
    const other = readdirSync(join(GXB_SITE, "files")).find((file) => !name.endsWith(file));
    answer.writeHead(200, { "Content-Type": "application/gzip" }).end(readFileSync(join(GXB_SITE, site.broken === "other" ? `files/${other}` : name)));
  }).listen(0, "127.0.0.1");
  await once(server, "listening");
  site.address = `http://127.0.0.1:${server.address().port}/galaxy-box/`;
  try {
    await body(site);
    // Nothing of the player's goes there, and nothing else is asked for. Some browsers look for an icon.
    assert.deepEqual(site.asked.filter((url) => !/^\/(galaxy-box\/(files\/[0-9a-f]{16}\.gz)?|favicon\.ico)$/.test(url)), []);
  } finally {
    server.closeAllConnections();
    server.close();
  }
}

function onSite(name, init, body) {
  test(`website: ${name}`, { timeout: 120_000 }, () => serve(async (site) => {
    const context = await browser.newContext({ acceptDownloads: true }), problems = [];
    try {
      context.on("console", (m) => problems.push(`${m.type()}: ${m.text()}`));
      context.on("weberror", (e) => problems.push(String(e.error())));
      if (init) await context.addInitScript(init);
      const page = await context.newPage();
      page.setDefaultTimeout(60_000);
      await page.goto(site.address);
      await body(page, site);
      if (!site.complains) assert.deepEqual(problems, []);
    } finally {
      await context.close();
    }
  }));
}
const loaded = ({ asked }) => asked.filter((url) => url.includes("/files/")).length;

onSite("Galaxy-Box is loaded once, and only for somebody with the right disc", fakePicker, async (page, site) => {
  await page.locator("#file").setInputFiles(disc("european.iso"));
  await heading(page, "This file can't be used");
  assert.equal(loaded(site), 0);
  await inputs.RVZ(page);
  await good(page);
  await build(page);
  sameFolder(await savedFiles(page), 1);
  await page.getByRole("button", { name: "Start again" }).click();
  await inputs.RVZ(page);
  await good(page);
  await asImage(page);
  await build(page, "Your Xbox ISO is ready");
  sameImage((await savedFiles(page))["Galaxy-Box.iso"], 1);
  assert.equal(loaded(site), Object.keys(own).length);
});

for (const [broken, why] of [["gone", "answer 404"], ["other", "other bytes than expected"]]) {
  onSite(`files that are ${broken}: says so, leaves nothing, and goes on when they are back`, fakePicker, async (page, site) => {
    site.complains = true; // the browser itself, about the 404
    site.broken = broken;
    await inputs.RVZ(page);
    await good(page);
    await start(page);
    await page.getByText(`Galaxy-Box itself couldn't be loaded (${why}).`).waitFor();
    assert.deepEqual(await savedFiles(page), {});
    site.broken = null;
    await build(page);
    sameFolder(await savedFiles(page), 1);
  });
}

// Debug mode, folded away below the steps: a small file more in the folder, in the ISO and in the update
const DEBUG = /^While this file is beside default\.xbe, Galaxy-Box starts with Debug mode on\./;
const tickDebug = async (page) => {
  assert.equal(await page.locator("#debug-mode").isVisible(), false);
  await page.getByText("Want a level select?").click();
  await page.getByLabel("Debug mode").check();
};
onSite("debug mode, for those who look for it: the folder", fakePicker, async (page) => {
  await tickDebug(page);
  await inputs.RVZ(page);
  await good(page);
  await build(page);
  const { ["Galaxy-Box/debugmode.txt"]: more, ...rest } = await savedFiles(page);
  assert.match(String(more), DEBUG);
  sameFolder(rest, 1);
});
onSite("debug mode: the ISO", fakePicker, async (page) => {
  await tickDebug(page);
  await inputs.RVZ(page);
  await good(page);
  await asImage(page);
  await build(page, "Your Xbox ISO is ready");
  assert.ok((await savedFiles(page))["Galaxy-Box.iso"].includes("debugmode.txt"));
});
onSite("debug mode: only the new version, and unticked again", null, async (page) => {
  await tickDebug(page);
  await page.getByText("only want the new version").click();
  for (const there of [true, false]) {
    await page.getByLabel("Debug mode").setChecked(there);
    const waiting = page.waitForEvent("download");
    await page.getByRole("button", { name: "Save the new version" }).click();
    const files = insideZip(readFileSync(await (await waiting).path()));
    assert.equal("Galaxy-Box/debugmode.txt" in files, there);
    if (there) assert.match(String(files["Galaxy-Box/debugmode.txt"]), DEBUG);
  }
});

onSite("only the new version", null, async (page, site) => {
  await page.getByText("only want the new version").click();
  const waiting = page.waitForEvent("download");
  await page.getByRole("button", { name: "Save the new version" }).click();
  const files = insideZip(readFileSync(await (await waiting).path()));
  for (const [name, bytes] of Object.entries(own)) assert.ok(bytes.equals(files[`Galaxy-Box/${name}`]), name);
  assert.equal(loaded(site), Object.keys(own).length);
});

onPage("a phone is sent to a computer", { context: { ...devices["Pixel 7"] } }, async (page) => {
  assert.ok(await page.getByText("You need a computer for this").isVisible());
});

onPage("a full disk says so and leaves nothing", { init: `(${fakePicker})(); window.failAt = 0` }, async (page) => {
  await inputs.RVZ(page);
  await good(page);
  await start(page);
  await heading(page, "Your files couldn't be made");
  assert.match(await problem(page), /Saving failed \(The disk is full\)\. Check that there is enough free space/);
  await page.waitForFunction(() => saved.size === 0);
});

// What the player reads is the core's own message, whole.
const failures = {
  "european.iso": ["This file can't be used", "This is the European version of the game. This tool needs the USA disc, RMGE01."],
  "damaged.iso": [
    "This file can't be used",
    "The dump is damaged at: Movies/Intro.thp. Copy it again from where you saved it, or make a new dump of your disc.",
  ],
  "short.iso": [
    "This file can't be used",
    "The dump is cut short: the end of the file is missing. Copy it again from where you saved it, or make a new dump of your disc. " +
      "If it is in several parts (.wbf1, .part1), keep them in one folder, open the first in Dolphin, and use Convert File to make one RVZ.",
  ],
};

for (const [name, [title, message]] of Object.entries(failures)) {
  onPage(`${name}: the right message, and a way on`, {}, async (page) => {
    await page.locator("#file").setInputFiles([disc(name), disc("test.key")]);
    await heading(page, title);
    assert.equal(await problem(page), message);
    await page.getByRole("button", { name: "Choose another file" }).click();
    await heading(page, "Choose your copy of the disc");
  });
}

onPage("the page players get refuses a made-up disc", { path: () => GXB_PAGE }, async (page) => {
  await page.locator("#file").setInputFiles(disc("disc.rvz"));
  await heading(page, "This file can't be used");
  assert.match(await problem(page), /^The game's program \(main\.dol\) isn't the one this tool needs\./);
});

onPage("a wrong disc is named before a key is asked for", { path: () => GXB_PAGE }, async (page) => {
  await page.locator("#file").setInputFiles(disc("european.iso"));
  await heading(page, "This file can't be used");
  assert.match(await problem(page), /^This is the European version/);
});

onPage("an encrypted dump asks for the player's key: from a file", {}, async (page) => {
  await page.locator("#file").setInputFiles(disc("disc.iso"));
  await heading(page, "Turn this file into an .rvz first");
  // The way with Dolphin is what players see. The key is for those who look for it, and nothing is called wrong yet.
  assert.equal(await page.locator("#problem .dolphin li:visible").count(), 5);
  assert.ok(await page.locator("#problem-text").isHidden());
  assert.ok(await page.locator("#key-text").isHidden());
  assert.match(await problem(page), /^This ISO file is encrypted\. Open it in Dolphin, right-click it, choose Convert File, pick RVZ/);
  await page.locator("#key").setInputFiles(disc("wrong.key"));
  await page.getByText("That key doesn't open this disc.").waitFor();
  await page.locator("#key").setInputFiles(disc("dol.sha1"));
  await page.getByText("That isn't a key. A key is 32 characters").waitFor();
  await page.locator("#key").setInputFiles(disc("test.key"));
  await good(page);
});

onPage("an encrypted dump asks for the player's key: pasted", {}, async (page) => {
  const field = page.getByLabel("Paste the key here");
  const use = page.getByRole("button", { name: "Use this key" });
  const key = readFileSync(disc("test.key"));
  const hex = key.length === 16 ? key.toString("hex") : key.toString("latin1").trim();
  await page.locator("#file").setInputFiles(disc("disc.iso"));
  await heading(page, "Turn this file into an .rvz first");
  await page.getByText("I have my own Wii's common key instead").click();
  for (const [text, answer] of [
    ["", "Paste the key into the field first."],
    [hex.slice(1), "it has 31 characters instead of 32"],
    [`key=${hex}`, "it has other characters in it"],
  ]) {
    await field.fill(text);
    await use.click();
    await page.getByText(answer).waitFor();
    assert.equal(await field.inputValue(), text);
  }
  await field.fill("00".repeat(16));
  await use.click();
  await page.getByText("That key doesn't open this disc.").waitFor();
  assert.equal(await field.inputValue(), "");
  // As people copy it: in groups, in capitals, with a line end.
  await field.fill(` ${hex.toUpperCase().match(/../g).join(" ")} `);
  await field.press("Enter");
  await good(page);
});

onPage("a file no converter knows stops the build", { init: fakePicker }, async (page) => {
  await page.locator("#file").setInputFiles(disc("unknown.rvz"));
  await good(page);
  await start(page);
  await heading(page, "Your files couldn't be made");
  assert.equal(await problem(page), "movies/strange.xyz: unknown file type, no converter for it");
  assert.match(await page.locator("#problem-next").textContent(), /fault in the tool/);
});

// Only the real program can be converted, so this is as far as it goes here. It shows that main.dol is sent there.
onPage("the disc's program goes through its converter", { path: () => withProgram, init: fakePicker }, async (page) => {
  await inputs.RVZ(page);
  await good(page);
  await start(page);
  await heading(page, "Your files couldn't be made");
  assert.match(await problem(page), /^main\.dol: program: not the program of the USA disc/);
});

onPage("not a disc, and too many files", {}, async (page) => {
  await page.locator("#file").setInputFiles(GXB_PAGE);
  await page.getByText("This isn't a Wii disc image. Drop in an RVZ").waitFor();
  await page.locator("#file").setInputFiles([disc("disc.iso"), disc("disc.rvz")]);
  await page.getByText("That was 2 files. Drop in one disc image").waitFor();
});

// Both steps, stopped by hand while they run. The clicks come from inside the page, so none is too late.
for (const step of ["Checking your copy", "Making your Xbox files"]) {
  onPage(`cancel while: ${step}`, { init: fakePicker }, async (page) => {
    await page.evaluate((title) => {
      const seen = new MutationObserver(() => {
        if (document.getElementById("working-title").textContent !== title || !/^\d/.test(document.getElementById("amount").textContent)) return;
        seen.disconnect();
        document.getElementById("cancel").click();
      });
      seen.observe(document.body, { subtree: true, childList: true, characterData: true, attributes: true });
    }, step);
    await inputs["ISO and key file"](page);
    if (step.startsWith("Making")) {
      await good(page);
      await start(page);
    }
    await heading(page, "Choose your copy of the disc");
    assert.equal(await page.locator("#choose-note").textContent(), "Cancelled. Nothing was saved.");
    await page.waitForFunction(() => saved.size === 0);
    // And everything still works afterwards.
    await inputs.RVZ(page);
    await good(page);
    await build(page);
  });
}

onPage("the page's own policy stops every request, also from a worker", { path: () => GXB_PAGE, complains: true }, async (page) => {
  let arrived = 0;
  const server = createServer((_, answer) => (arrived++, answer.end())).listen(0, "127.0.0.1");
  await once(server, "listening");
  const stopped = await page.evaluate(async (address) => {
    const got = [];
    addEventListener("securitypolicyviolation", (e) => got.push(e.effectiveDirective));
    new Image().src = address;
    await fetch(address).catch(() => {});
    const inWorker = `fetch("${address}").catch(() => {}); addEventListener("securitypolicyviolation", (e) => postMessage(e.effectiveDirective))`;
    const worker = new Worker(URL.createObjectURL(new Blob([inWorker])));
    got.push(`worker ${await new Promise((resolve) => (worker.onmessage = (e) => resolve(e.data)))}`);
    return got.sort();
  }, `http://127.0.0.1:${server.address().port}/x`);
  server.close();
  assert.deepEqual(stopped, ["connect-src", "img-src", "worker connect-src"]);
  assert.equal(arrived, 0);
});

// Real drops, made by the browser itself from paths on this computer.
async function drop(page, paths) {
  // The whole page takes files, also when the frame for them isn't on it.
  const { x, y, width, height } = await page.locator("#drop").boundingBox() ?? await page.locator("main").boundingBox();
  const cdp = await page.context().newCDPSession(page);
  const data = { items: [], files: paths, dragOperationsMask: 1 };
  for (const type of ["dragEnter", "dragOver", "drop"]) {
    await cdp.send("Input.dispatchDragEvent", { type, x: x + width / 2, y: Math.min(y + height / 2, page.viewportSize().height - 10), data });
  }
}

onPage("dropping an image with its key", {}, async (page) => {
  await drop(page, [disc("disc.iso"), disc("test.key")]);
  await good(page);
});

onPage("dropping a file that needs no key, where a key is asked for", {}, async (page) => {
  await page.locator("#file").setInputFiles(disc("disc.iso"));
  await heading(page, "Turn this file into an .rvz first");
  await drop(page, [disc("disc.rvz")]);
  await good(page);
});

onPage("the button for the new .rvz opens the window for files at once", {}, async (page) => {
  await page.locator("#file").setInputFiles(disc("disc.iso"));
  await heading(page, "Turn this file into an .rvz first");
  const asks = page.waitForEvent("filechooser");
  await page.getByRole("button", { name: "Choose the .rvz file" }).click();
  await (await asks).setFiles(disc("disc.rvz"));
  await good(page);
});

onPage("dropping the keys.bin of a console's backup", {}, async (page) => {
  const key = readFileSync(disc("test.key"));
  const backup = Buffer.alloc(1024, 7);
  (key.length === 16 ? key : Buffer.from(key.toString("latin1").trim(), "hex")).copy(backup, 0x114);
  const path = join(mkdtempSync(join(tmpdir(), "gxb-key-")), "keys.bin");
  try {
    writeFileSync(path, backup);
    await drop(page, [disc("disc.iso"), path]); // together
    await good(page);
    await page.reload();
    await page.locator("#file").setInputFiles(disc("disc.iso"));
    await heading(page, "Turn this file into an .rvz first");
    await drop(page, [path]); // afterwards
    await good(page);
  } finally {
    rmSync(dirname(path), { recursive: true });
  }
});

onPage("dropping a folder", {}, async (page) => {
  await drop(page, [disc("extracted")]);
  await good(page);
});

// A folder of Chromium's own, on the disk, in place of one of the player's: no test can click the window that lets a page write into
// those. The page is handed the same kind of folder and writes it the same way. Chromium has one only for pages with an address.
async function onChromiumsDisk(profile, body) {
  const context = await chromium.launchPersistentContext(profile, {});
  try {
    const page = await context.newPage();
    page.setDefaultTimeout(60_000);
    const address = "https://galaxy-box.invalid/";
    await page.route(address, (route) => route.fulfill({ contentType: "text/html", body: readFileSync(smallParts, "utf8") }));
    await page.addInitScript(() => {
      window.showDirectoryPicker = async () => (await navigator.storage.getDirectory()).getDirectoryHandle("My pack", { create: true });
    });
    await page.goto(address);
    await body(page, context);
  } finally {
    await context.close().catch(() => {});
  }
}

const onDisk = async (page) => {
  const files = await page.evaluate(async () => {
    const found = {};
    const walk = async (folder, path) => {
      for await (const [name, handle] of folder.entries()) {
        if (handle.kind === "directory") {
          await walk(handle, `${path}${name}/`);
          continue;
        }
        const url = await new Promise(async (good) => {
          const reader = new FileReader();
          reader.onload = () => good(reader.result);
          reader.readAsDataURL(await handle.getFile());
        });
        found[path + name] = url.slice(url.indexOf(",") + 1);
      }
    };
    await walk(await showDirectoryPicker(), "");
    return found;
  });
  return Object.fromEntries(Object.entries(files).sort().map(([name, text]) => [name, Buffer.from(text, "base64")]));
};

test("files in a folder on the disk", { timeout: 120_000 }, () =>
  onChromiumsDisk(mkdtempSync(join(work, "chromium-")), async (page) => {
    await inputs.RVZ(page);
    await good(page);
    await build(page);
    sameFolder(await onDisk(page), 1);
  }));

test("a browser that is killed while it writes leaves nothing that looks like a pack", { timeout: 120_000 }, async () => {
  const profile = mkdtempSync(join(work, "chromium-"));
  await onChromiumsDisk(profile, async (page, context) => {
    await inputs.RVZ(page);
    await good(page);
    // Stops for good once every file but GALAXY.GXP is in place: the worst moment.
    await page.evaluate(() => {
      const { close } = FileSystemWritableFileStream.prototype;
      let closed = 0;
      FileSystemWritableFileStream.prototype.close = async function () {
        const parts = [];
        const folder = await (await showDirectoryPicker()).getDirectoryHandle("Galaxy-Box");
        for await (const name of folder.keys()) if (/^GALAXY\.\w{3}$/.test(name)) parts.push(name);
        if (closed === document.querySelectorAll("[data-own]").length + parts.length - 1) return (window.stopped = true), new Promise(() => {});
        closed++;
        return close.call(this);
      };
    });
    await start(page);
    await page.waitForFunction(() => window.stopped);
    const { processInfo } = await (await context.browser().newBrowserCDPSession()).send("SystemInfo.getProcessInfo");
    const gone = new Promise((resolve) => context.once("close", resolve));
    process.kill(processInfo.find(({ type }) => type === "browser").id, "SIGKILL");
    await gone;
  });
  await onChromiumsDisk(profile, async (page) => {
    const left = await onDisk(page);
    assert.equal(left["Galaxy-Box/GALAXY.GXP"].length, 0);
    assert.ok(left["Galaxy-Box/GALAXY.001"].length);
    // The next one doesn't mix with that.
    await inputs.RVZ(page);
    await good(page);
    await start(page);
    await page.getByText('there is a new folder "Galaxy-Box 2" in it').waitFor();
  });
});

// --- browsers that can't open a folder ---

const mine = {
  webkit: {},
  // Its own home folder, so that it neither needs nor touches the one of whoever runs this.
  firefox: { env: { ...process.env, HOME: join(work, "home"), CFFIXED_USER_HOME: join(work, "home") } },
};

for (const [name, kind] of Object.entries({ firefox, webkit })) {
  const skip = !existsSync(kind.executablePath()) && `NOT RUN: npx --prefix tests/web playwright-core install ${name}`;
  const onKept = (what, body) => test(`${name}: ${what}`, { timeout: 90_000, skip }, async () => {
    // macOS makes a Downloads folder that can't be deleted, unless there is one.
    for (const folder of ["Library/Application Support", "Downloads", "Documents"]) mkdirSync(join(work, "home", folder), { recursive: true });
    const profile = mkdtempSync(join(work, `${name}-`));
    const open = () => kind.launchPersistentContext(profile, { acceptDownloads: true, ...mine[name] });
    const address = pathToFileURL(smallParts).href;
    const visit = async (context, at = address) => {
      const page = await context.newPage();
      page.setDefaultTimeout(60_000);
      // WebKit says this when the page tries whether a worker can read, and it can't.
      page.on("console", (m) => /^Cannot load blob:null/.test(m.text()) || assert.fail(`${m.type()}: ${m.text()}`));
      page.on("pageerror", (e) => assert.fail(String(e)));
      await page.goto(at);
      return page;
    };
    let context = await open();
    try {
      await body(await visit(context), {
        another: () => visit(context),
        visitAt: (at) => visit(context, at),
        reopen: async () => {
          await context.close();
          return visit((context = await open()));
        },
      });
    } finally {
      await context.close();
    }
  });
  onKept("the website gives one ZIP file", (_page, { visitAt }) => serve(async (site) => {
    const page = await visitAt(site.address);
    await inputs.RVZ(page);
    await good(page);
    await build(page);
    sameFolder(insideZip((await downloads(page))["Galaxy-Box.zip"]), 1);
    assert.equal(loaded(site), Object.keys(own).length);
  }));
  // What the page keeps on the disk.
  const kept = (page, places = ["galaxy-box-dump", "galaxy-box"]) => page.evaluate(async (places) => {
    const names = [];
    const root = await navigator.storage.getDirectory();
    for (const place of places) {
      try {
        for await (const inside of (await root.getDirectoryHandle(place)).keys()) names.push(`${place}/${inside}`);
      } catch {
        // Not there, or on its way out.
      }
    }
    return names.sort();
  }, places);
  const nothingKept = async (page) => {
    while ((await kept(page)).length) await new Promise((resolve) => setTimeout(resolve, 100));
  };

  onKept("one ZIP file to save, and nothing stays behind", async (page) => {
    await inputs.RVZ(page);
    await good(page);
    await build(page);
    const { "Galaxy-Box.zip": zip, ...more } = await downloads(page);
    assert.deepEqual(more, {});
    sameFolder(insideZip(zip), 1);
    assert.ok((await kept(page)).length);
    await page.getByRole("button", { name: "Start again" }).click();
    await heading(page, "Choose your copy of the disc");
    await nothingKept(page);
  });

  onKept("cancel while it saves, and nothing stays behind", async (page) => {
    await inputs.RVZ(page);
    await good(page);
    await page.evaluate(() => {
      const { postMessage } = Worker.prototype;
      let count = 0;
      Worker.prototype.postMessage = function (message, ...more) {
        if (message.do === "put" && message.place === "galaxy-box" && ++count > 3) window.stopped = true;
        else postMessage.call(this, message, ...more);
      };
    });
    await start(page);
    await page.waitForFunction(() => window.stopped);
    assert.ok((await kept(page)).length);
    await page.getByRole("button", { name: "Cancel" }).click();
    await heading(page, "Choose your copy of the disc");
    await nothingKept(page);
  });

  onKept("an Xbox ISO as one file", async (page) => {
    await inputs["ISO and key file"](page);
    await good(page);
    await asImage(page);
    await build(page, "Your Xbox ISO is ready");
    const { "Galaxy-Box.iso": image, ...more } = await downloads(page);
    assert.deepEqual(more, {});
    sameImage(image, 1);
  });

  onKept("another tab leaves the files alone, and a new visit clears them away", async (page, { another, reopen }) => {
    await inputs.RVZ(page);
    await good(page);
    await build(page);
    const files = await kept(page);
    assert.ok(files.every((name) => name.startsWith("galaxy-box/")), "the copy of the dump is still there");
    const second = await another();
    await inputs.RVZ(second);
    await good(second);
    await start(second);
    await second.getByText("This page is open in another tab").waitFor();
    assert.deepEqual(await kept(page, ["galaxy-box"]), files);
    sameFolder(insideZip((await downloads(page))["Galaxy-Box.zip"]), 1);
    const later = await reopen();
    await nothingKept(later);
  });
}

test("webkit: a private window says what to do", { timeout: 60_000, skip: !existsSync(webkit.executablePath()) && "NOT RUN" }, async () => {
  const its = await webkit.launch();
  try {
    const page = await (await its.newContext()).newPage();
    await page.goto(pathToFileURL(smallParts).href);
    await inputs.RVZ(page);
    await page.getByText("If this is a private window, open the page in a normal one.").waitFor();
  } finally {
    await its.close();
  }
});

onPage("works from the keyboard", { init: fakePicker }, async (page) => {
  const chooser = page.waitForEvent("filechooser");
  await page.keyboard.press("Tab");
  assert.equal(await page.evaluate(() => document.activeElement.id), "pick-file");
  await page.keyboard.press("Enter");
  await (await chooser).setFiles(disc("disc.rvz"));
  await good(page);
  // The new part has the focus, so the next stops are its own.
  for (const id of ["ready-title", null, "build"]) {
    if (id) assert.equal(await page.evaluate(() => document.activeElement.id), id);
    await page.keyboard.press(id === "build" ? "Enter" : "Tab");
  }
  await heading(page, "Your files are ready");
});

// Everything a player can come to, in both color schemes and at phone width.
for (const [look, options] of Object.entries({
  light: { colorScheme: "light", viewport: { width: 1000, height: 1100 } },
  dark: { colorScheme: "dark", viewport: { width: 1000, height: 1100 } },
  narrow: { colorScheme: "light", viewport: { width: 320, height: 900 } },
})) {
  onPage(`no sideways scrolling, and names for everything: ${look}`, { init: fakePicker, context: options }, async (page) => {
    const inspect = async (stage) => {
      const { wide, nameless } = await page.evaluate(() => ({
        wide: document.documentElement.scrollWidth - innerWidth,
        nameless: [...document.querySelectorAll("button, a, input, progress, img")]
          .filter((e) => !(e.alt || e.ariaLabel || e.getAttribute("aria-labelledby") || e.textContent.trim() || e.labels?.length))
          .map((e) => e.outerHTML),
      }));
      assert.ok(wide <= 0, `${stage} is ${wide} pixels too wide`);
      assert.deepEqual(nameless, []);
      if (GXB_SHOTS) await page.screenshot({ path: join(GXB_SHOTS, `${look}-${stage}.png`), fullPage: true });
    };
    await inspect("choose");
    for (const line of await page.locator("#choose summary").all()) await line.click();
    await inspect("choose-open");
    await page.locator("#file").setInputFiles(disc("short.iso"));
    await heading(page, "Turn this file into an .rvz first");
    await inspect("key");
    await page.getByText("I have my own Wii's common key instead").click();
    await inspect("key-open");
    await page.locator("#key").setInputFiles(disc("test.key"));
    await page.getByText("cut short").waitFor();
    await inspect("problem");
    await inputs.RVZ(page);
    await good(page);
    await inspect("ready");
    await asImage(page);
    await inspect("ready-image");
    await page.getByLabel("A folder for the Xbox's hard drive").check();
    await build(page);
    await inspect("done");
  });
}
