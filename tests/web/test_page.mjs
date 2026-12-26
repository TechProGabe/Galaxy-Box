// The built page in a real browser, opened as a file, with made-up discs.
//
//   python3 tests/web/run.py            builds everything this needs, then runs it
//
// GXB_PAGE, GXB_DISCS and GXB_PREP say where the page, the discs of discs.rs and gxprep are.

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { once } from "node:events";
import { mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createServer } from "node:http";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { after, before, test } from "node:test";
import { pathToFileURL } from "node:url";
import { chromium } from "playwright-core";

const { GXB_PAGE, GXB_DISCS, GXB_PREP, GXB_SHOTS } = process.env;
const disc = (name) => join(GXB_DISCS, name);
const work = mkdtempSync(join(tmpdir(), "gxb-page-"));

let browser, testPage, smallParts, withProgram;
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
  const changed = script.replace(/partBytes: \d+ << 20/g, "partBytes: 1 << 20");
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
  [1, 512, 1936].forEach(gxprep);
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

// Browsers without a folder picker, which is also the way a test can take the files.
const noPicker = () => delete window.showDirectoryPicker;

// A folder in memory in place of the browser's own window, which a test can't click. Same calls, same rules.
function fakePicker() {
  const files = new Map();
  window.saved = files;
  window.showDirectoryPicker = async () => ({
    name: "My pack",
    async *keys() {
      yield* files.keys();
    },
    async getFileHandle(name) {
      if (!files.has(name)) files.set(name, new Uint8Array());
      return {
        async createWritable() {
          let bytes = new Uint8Array(0);
          return {
            async write({ type, position, data }) {
              if (type !== "write") throw new Error(type);
              if (window.failAt !== undefined && position >= window.failAt) throw new Error("The disk is full");
              if (position + data.length > bytes.length) {
                const more = new Uint8Array(position + data.length);
                more.set(bytes);
                bytes = more;
              }
              bytes.set(data, position);
            },
            async close() {
              files.set(name, bytes);
            },
            async abort() {},
          };
        },
      };
    },
    async removeEntry(name) {
      files.delete(name);
    },
  });
}

const heading = (page, text) => page.getByRole("heading", { name: text, level: 2 }).waitFor();
const problem = (page) => page.locator("#problem-text").textContent();

async function downloadPack(page) {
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

async function build(page) {
  await heading(page, "Your dump is good");
  await page.getByRole("button", { name: /build/i }).click();
  await heading(page, "Your game pack is ready");
  assert.equal(await page.locator("#root").textContent(), expected[1].root);
  assert.equal(await page.locator("#skipped").textContent(), "Left out on purpose, because only the Wii uses them: opening.bnr (1 in all).");
}

const inputs = {
  RVZ: async (page) => page.locator("#file").setInputFiles(disc("disc.rvz")),
  "ISO and key file": async (page) => page.locator("#file").setInputFiles([disc("disc.iso"), disc("test.key")]),
  "extracted folder": async (page) => page.locator("#folder").setInputFiles(disc("extracted")),
};

for (const [name, choose] of Object.entries(inputs)) {
  onPage(`${name} becomes the pack gxprep makes`, { init: noPicker }, async (page) => {
    await choose(page);
    await build(page);
    samePack(await downloadPack(page), 512);
  });
}

onPage("several parts, as downloads", { path: () => smallParts, init: noPicker }, async (page) => {
  await inputs.RVZ(page);
  await build(page);
  samePack(await downloadPack(page), 1);
});

async function savedPack(page) {
  const got = {};
  for (const name of await page.evaluate(() => [...saved.keys()])) {
    const text = await page.evaluate((n) => btoa(Array.from(saved.get(n), (c) => String.fromCharCode(c)).join("")), name);
    got[name] = Buffer.from(text, "base64");
  }
  return got;
}

onPage("several parts, in a folder", { path: () => smallParts, init: fakePicker }, async (page) => {
  await inputs.RVZ(page);
  await build(page);
  samePack(await savedPack(page), 1);
});

onPage("the pack goes into a folder where the browser can do that", { init: fakePicker }, async (page) => {
  await inputs.RVZ(page);
  await build(page);
  assert.match(await page.locator("#done-text").textContent(), /in the folder My pack/);
  samePack(await savedPack(page), 1936);
  // A second pack may not land on top of the first.
  await page.getByRole("button", { name: "Start again" }).click();
  await inputs.RVZ(page);
  await heading(page, "Your dump is good");
  await page.getByRole("button", { name: /build/i }).click();
  await page.getByText("already holds a pack (GALAXY.GXP)").waitFor();
});

onPage("a full disk says so and leaves nothing", { init: `(${fakePicker})(); window.failAt = 0` }, async (page) => {
  await inputs.RVZ(page);
  await heading(page, "Your dump is good");
  await page.getByRole("button", { name: /build/i }).click();
  await heading(page, "The pack couldn't be made");
  assert.match(await problem(page), /Saving the pack failed \(The disk is full\)\. Check that there is enough free space/);
  await page.waitForFunction(() => saved.size === 0);
});

// What the player reads is the core's own message, whole.
const failures = {
  "european.iso": ["This dump can't be used", "This is the European version of the game. This tool needs the USA disc, RMGE01."],
  "damaged.iso": [
    "This dump can't be used",
    "The dump is damaged at: Movies/Intro.thp. Copy it again from where you saved it, or make a new dump of your disc.",
  ],
  "short.iso": [
    "This dump can't be used",
    "The dump is cut short: the end of the file is missing. Copy it again from where you saved it, or make a new dump of your disc. " +
      "If it is in several parts (.wbf1, .part1), keep them in one folder, open the first in Dolphin, and use Convert File to make one RVZ.",
  ],
};

for (const [name, [title, message]] of Object.entries(failures)) {
  onPage(`${name}: the right message, and a way on`, {}, async (page) => {
    await page.locator("#file").setInputFiles([disc(name), disc("test.key")]);
    await heading(page, title);
    assert.equal(await problem(page), message);
    await page.getByRole("button", { name: "Choose another dump" }).click();
    await heading(page, "Choose your dump");
  });
}

onPage("the page players get refuses a made-up disc", { path: () => GXB_PAGE }, async (page) => {
  await page.locator("#file").setInputFiles(disc("disc.rvz"));
  await heading(page, "This dump can't be used");
  assert.match(await problem(page), /^The game's program \(main\.dol\) isn't the one this tool needs\./);
});

onPage("a wrong disc is named before a key is asked for", { path: () => GXB_PAGE }, async (page) => {
  await page.locator("#file").setInputFiles(disc("european.iso"));
  await heading(page, "This dump can't be used");
  assert.match(await problem(page), /^This is the European version/);
});

onPage("an encrypted dump asks for the player's key", {}, async (page) => {
  await page.locator("#file").setInputFiles(disc("disc.iso"));
  await heading(page, "A key file is needed");
  assert.match(await problem(page), /^This ISO file is encrypted, and no key file was given\. .* Or add your own console's key file\.$/);
  await page.locator("#key").setInputFiles(disc("wrong.key"));
  await page.getByText("The key file doesn't open this disc.").waitFor();
  await page.locator("#key").setInputFiles(disc("dol.sha1"));
  await page.getByText("The key file isn't usable.").waitFor();
  await page.locator("#key").setInputFiles(disc("test.key"));
  await heading(page, "Your dump is good");
});

onPage("a file no converter knows stops the build", { init: noPicker }, async (page) => {
  await page.locator("#file").setInputFiles(disc("unknown.rvz"));
  await heading(page, "Your dump is good");
  await page.getByRole("button", { name: /build/i }).click();
  await heading(page, "The pack couldn't be made");
  assert.equal(await problem(page), "movies/strange.xyz: unknown file type, no converter for it");
  assert.match(await page.locator("#problem-next").textContent(), /fault in the tool/);
});

// Only the real program can be converted, so this is as far as it goes here. It shows that main.dol is sent there.
onPage("the disc's program goes through its converter", { path: () => withProgram, init: noPicker }, async (page) => {
  await inputs.RVZ(page);
  await heading(page, "Your dump is good");
  await page.getByRole("button", { name: /build/i }).click();
  await heading(page, "The pack couldn't be made");
  assert.match(await problem(page), /^main\.dol: program: not the program of the USA disc/);
});

onPage("not a disc, and too many files", {}, async (page) => {
  await page.locator("#file").setInputFiles(GXB_PAGE);
  await page.getByText("This isn't a Wii disc image. Drop in an RVZ").waitFor();
  await page.locator("#file").setInputFiles([disc("disc.iso"), disc("disc.rvz")]);
  await page.getByText("That was 2 files. Drop in one disc image").waitFor();
});

// Both steps, stopped by hand while they run. The clicks come from inside the page, so none is too late.
for (const step of ["Checking your dump", "Building the game pack"]) {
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
    if (step.startsWith("Building")) {
      await heading(page, "Your dump is good");
      await page.getByRole("button", { name: /build/i }).click();
    }
    await heading(page, "Choose your dump");
    assert.equal(await page.locator("#choose-note").textContent(), "Cancelled. Nothing was saved.");
    await page.waitForFunction(() => saved.size === 0);
    // And everything still works afterwards.
    await inputs.RVZ(page);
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
  const { x, y, width, height } = await page.locator("#drop").boundingBox();
  const cdp = await page.context().newCDPSession(page);
  const data = { items: [], files: paths, dragOperationsMask: 1 };
  for (const type of ["dragEnter", "dragOver", "drop"]) {
    await cdp.send("Input.dispatchDragEvent", { type, x: x + width / 2, y: y + height / 2, data });
  }
}

onPage("dropping an image with its key", {}, async (page) => {
  await drop(page, [disc("disc.iso"), disc("test.key")]);
  await heading(page, "Your dump is good");
});

onPage("dropping a folder", {}, async (page) => {
  await drop(page, [disc("extracted")]);
  await heading(page, "Your dump is good");
});

onPage("works from the keyboard", { init: noPicker }, async (page) => {
  const chooser = page.waitForEvent("filechooser");
  await page.keyboard.press("Tab");
  assert.equal(await page.evaluate(() => document.activeElement.id), "pick-file");
  await page.keyboard.press("Enter");
  await (await chooser).setFiles(disc("disc.rvz"));
  await heading(page, "Your dump is good");
  // The new part has the focus, so the next stops are its own.
  for (const id of ["ready-title", null, "build"]) {
    if (id) assert.equal(await page.evaluate(() => document.activeElement.id), id);
    await page.keyboard.press(id === "build" ? "Enter" : "Tab");
  }
  await heading(page, "Your game pack is ready");
});

// Everything a player can come to, in both color schemes and at phone width.
for (const [look, options] of Object.entries({
  light: { colorScheme: "light", viewport: { width: 1000, height: 1100 } },
  dark: { colorScheme: "dark", viewport: { width: 1000, height: 1100 } },
  narrow: { colorScheme: "light", viewport: { width: 320, height: 900 } },
})) {
  onPage(`no sideways scrolling, and names for everything: ${look}`, { init: noPicker, context: options }, async (page) => {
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
    await page.locator("#file").setInputFiles(disc("short.iso"));
    await page.getByText("no key file was given").waitFor();
    await inspect("key");
    await page.locator("#key").setInputFiles(disc("test.key"));
    await page.getByText("cut short").waitFor();
    await inspect("problem");
    await inputs.RVZ(page);
    await heading(page, "Your dump is good");
    await inspect("ready");
    await build(page);
    await inspect("done");
  });
}
