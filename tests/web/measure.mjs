// Time and peak memory for a big made-up disc, all the way to files on the disk: python3 tests/web/run.py --big 410
// Memory is that of all of the browser's processes together, read again and again: on a Mac what Activity Monitor shows, on Linux the
// resident size, which counts shared pages more than once.

import assert from "node:assert/strict";
import { execFile, execFileSync } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, realpathSync, rmSync, statSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { pathToFileURL } from "node:url";
import { promisify } from "node:util";
import { chromium, firefox, webkit } from "playwright-core";

const { GXB_PAGE, GXB_DISCS, GXB_PREP } = process.env;
const ask = promisify(execFile);
const disc = (name) => join(GXB_DISCS, name);
const work = mkdtempSync(join(realpathSync(tmpdir()), "gxb-measure-"));
const mb = (bytes) => `${Math.round(bytes / 1e6)} MB`;

async function memory(kind) {
  // Some of WebKit's processes are nobody's children, but all are in the browser's folder. Chromium without a window has another one than
  // executablePath() says, with the same beginning.
  const folder = /^.*\/(chromium|firefox|webkit)(?=[^/]*-\d+\/)/.exec(kind.executablePath())[0];
  const { stdout } = await ask("ps", ["-axo", "pid=,rss=,command="], { maxBuffer: 1 << 26 });
  const rows = stdout.split("\n").filter((row) => row.includes(folder)).map((row) => row.trim().split(/\s+/));
  if (process.platform !== "darwin") return rows.reduce((sum, [, rss]) => sum + rss * 1024, 0);
  const ours = new Set(rows.map(([pid]) => pid));
  const { stdout: top } = await ask("top", ["-l", "1", "-stats", "pid,mem"], { maxBuffer: 1 << 26 });
  let sum = 0;
  for (const [, pid, n, unit] of top.matchAll(/^(\d+)\*?\s+(\d+)([BKMG])/gm)) {
    if (ours.has(pid)) sum += n * { B: 1, K: 1024, M: 1024 ** 2, G: 1024 ** 3 }[unit];
  }
  return sum;
}

try {
  const said = execFileSync(GXB_PREP, ["pack", disc("files"), join(work, "pack")], { encoding: "utf8" });
  rmSync(disc("files"), { recursive: true });
  const root = /^root (\w{40})$/m.exec(said)[1];
  const parts = {};
  for (const name of readdirSync(join(work, "pack"))) {
    const path = join(work, "pack", name);
    parts[name] = { size: statSync(path).size };
  }
  rmSync(join(work, "pack"), { recursive: true });
  console.log(`The pack: ${Object.entries(parts).map(([name, { size }]) => `${name} ${mb(size)}`).join(", ")}`);

  const html = readFileSync(GXB_PAGE, "utf8").replace('id="test-dol">null<', `id="test-dol">"${readFileSync(disc("dol.sha1"), "utf8")}"<`);
  const file = join(work, "page.html");
  writeFileSync(file, html);
  for (const folder of ["Library/Application Support", "Downloads", "Documents"]) mkdirSync(join(work, "home", folder), { recursive: true });
  const home = { HOME: join(work, "home"), CFFIXED_USER_HOME: join(work, "home") };

  const wanted = process.env.GXB_BROWSERS?.split(",");
  for (const [name, kind] of Object.entries({ chromium, firefox, webkit })) {
    if (wanted && !wanted.includes(name)) continue;
    if (!existsSync(kind.executablePath())) {
      console.log(`${name}: NOT RUN, it isn't installed`);
      continue;
    }
    for (const [image, forImage] of [["disc.iso", false], ["disc.iso", true], ["disc.rvz", false]]) {
      if (!existsSync(disc(image))) continue;
      const profile = mkdtempSync(join(work, `${name}-`));
      const context = await kind.launchPersistentContext(profile, name === "firefox" ? { env: { ...process.env, ...home } } : {});
      const tab = await context.newPage();
      tab.setDefaultTimeout(1_800_000);
      let address = pathToFileURL(file).href;
      if (name === "chromium") {
        // In place of the player's folder: see test_page.mjs.
        address = "https://galaxy-box.invalid/";
        await tab.route(address, (route) => route.fulfill({ contentType: "text/html", body: html }));
        await tab.addInitScript(() => {
          window.showDirectoryPicker = async () => (await navigator.storage.getDirectory()).getDirectoryHandle("Movies", { create: true });
          window.showSaveFilePicker = async (o) => (await navigator.storage.getDirectory()).getFileHandle(o.suggestedName, { create: true });
        });
      }
      await tab.goto(address);
      const idle = await memory(kind);
      assert.ok(idle > 0, "the browser's processes weren't found");
      let peak = 0, isWatching = true;
      const watch = (async () => {
        while (isWatching) {
          peak = Math.max(peak, await memory(kind));
          await new Promise((resolve) => setTimeout(resolve, 100));
        }
      })();
      const step = async (action) => {
        peak = 0;
        const start = performance.now();
        await action();
        const seconds = (performance.now() - start) / 1000;
        // One look at least, however short the step was.
        peak = Math.max(peak, await memory(kind));
        return `${seconds.toFixed(1)} s, peak ${mb(peak)}`;
      };
      const heading = (title) => tab.getByRole("heading", { name: title }).waitFor();
      const line = [`${name}, ${image} (${mb(statSync(disc(image)).size)}) to ${forImage ? "an Xbox ISO" : "a pack"}: idle ${mb(idle)}`];
      line.push("check " + await step(async () => {
        await tab.locator("#file").setInputFiles(image === "disc.iso" ? [disc(image), disc("test.key")] : [disc(image)]);
        await heading("Your copy is good");
      }));
      if (forImage) {
        await tab.getByLabel("One Xbox ISO file").check();
      }
      line.push("build " + await step(async () => {
        await tab.locator("#build").click();
        await heading(/^Your .* ready$/);
      }));
      assert.equal(await tab.locator("#root").textContent(), root, "the pack differs from gxprep's");
      if (name !== "chromium") {
        const links = await tab.locator("#downloads a").all();
        assert.equal(links.length, 1);
        const saved = [];
        line.push("saving " + await step(async () => {
          for (const link of links) {
            const waiting = tab.waitForEvent("download");
            await link.click();
            const download = await waiting;
            assert.equal(await download.failure(), null);
            const path = await download.path();
            saved.push([download.suggestedFilename(), statSync(path).size]);
            await download.delete();
          }
        }));
        // What is in it is compared by test_page.mjs, on a smaller disc.
        assert.ok(saved[0][1] > Object.values(parts).reduce((sum, part) => sum + part.size, 0));
        // Takes the files off the disk before the next one.
        await tab.getByRole("button", { name: "Start again" }).click();
        await tab.waitForFunction(async () => {
          for await (const _ of (await navigator.storage.getDirectory()).keys()) return false;
          return true;
        });
      }
      isWatching = false;
      await watch;
      console.log(line.join("; "));
      await context.close();
      rmSync(profile, { recursive: true, force: true });
    }
  }
} finally {
  rmSync(work, { recursive: true, force: true });
}
