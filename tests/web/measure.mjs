// Time and peak memory for a big made-up disc: python3 tests/web/run.py --big 410
// Memory is the resident size of all of the browser's processes together, read several times a second. Mac and Linux only.

import assert from "node:assert/strict";
import { execFile, execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { pathToFileURL } from "node:url";
import { promisify } from "node:util";
import { chromium } from "playwright-core";

const { GXB_PAGE, GXB_DISCS, GXB_PREP } = process.env;
const disc = (name) => join(GXB_DISCS, name);
const work = mkdtempSync(join(tmpdir(), "gxb-measure-"));

// Everything this script started, without itself. A browser it only connected to would get copies of the files instead.
async function memory() {
  const asking = promisify(execFile)("ps", ["-axo", "pid=,ppid=,rss="]);
  const { stdout: rows } = await asking;
  const all = rows.trim().split("\n").map((row) => row.trim().split(/\s+/).map(Number));
  const family = new Set([process.pid]);
  for (let size = 0; size !== family.size; ) {
    size = family.size;
    for (const [pid, parent] of all) if (family.has(parent)) family.add(pid);
  }
  return all.reduce((sum, [pid, , rss]) => sum + (family.has(pid) && pid !== process.pid && pid !== asking.child.pid ? rss * 1024 : 0), 0);
}

// Takes the pack and forgets it, as a disk would.
function discard() {
  window.showDirectoryPicker = async () => ({
    name: "Nowhere",
    async *keys() {},
    getFileHandle: async () => ({ createWritable: async () => ({ async write() {}, async close() {} }) }),
  });
}

try {
  const said = execFileSync(GXB_PREP, ["pack", disc("files"), join(work, "pack")], { encoding: "utf8" });
  const root = /^root (\w{40})$/m.exec(said)[1];
  const html = readFileSync(GXB_PAGE, "utf8").replace('id="test-dol">null<', `id="test-dol">"${readFileSync(disc("dol.sha1"), "utf8")}"<`);
  const page = join(work, "page.html");
  writeFileSync(page, html);
  const mb = (bytes) => `${Math.round(bytes / 1e6)} MB`;
  for (const [name, files, folder] of [
    ["ISO, to a folder", ["disc.iso", "test.key"], true],
    ["RVZ, to a folder", ["disc.rvz"], true],
    ["RVZ, as downloads", ["disc.rvz"], false],
  ]) {
    const browser = await chromium.launch();
    const context = await browser.newContext();
    await context.addInitScript(folder ? discard : () => delete window.showDirectoryPicker);
    const tab = await context.newPage();
    tab.setDefaultTimeout(600_000);
    await tab.goto(pathToFileURL(page).href);
    const idle = await memory();
    let peak = 0, isWatching = true;
    const watch = (async () => {
      while (isWatching) {
        peak = Math.max(peak, await memory());
        await new Promise((resolve) => setTimeout(resolve, 100));
      }
    })();
    const step = async (action, title) => {
      peak = 0;
      const start = performance.now();
      await action();
      await tab.getByRole("heading", { name: title }).waitFor();
      return `${((performance.now() - start) / 1000).toFixed(1)} s, peak ${mb(peak)}`;
    };
    const check = await step(() => tab.locator("#file").setInputFiles(files.map(disc)), "Your dump is good");
    const build = await step(() => tab.locator("#build").click(), "Your game pack is ready");
    isWatching = false;
    await watch;
    assert.equal(await tab.locator("#root").textContent(), root, "the pack differs from gxprep's");
    console.log(`${name} (${mb(statSync(disc(files[0])).size)}): check ${check}; build ${build}; idle page ${mb(idle)}`);
    await browser.close();
  }
} finally {
  rmSync(work, { recursive: true, force: true });
}
