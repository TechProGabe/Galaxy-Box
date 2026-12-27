// The page: one stage visible at a time.

const $ = (id) => document.getElementById(id);
const STAGES = ["choose", "working", "ready", "done", "problem"];
const STEP = { choose: 0, ready: 2, done: 3 };

let job = null;
let dump = null; // what was chosen, to check it again with a key
let isKeyWanted = false;
let isBuilding = false;
let unsaved = 0; // files that wait for the player to save them, and are gone with the page

function show(stage, step = STEP[stage]) {
  for (const s of STAGES) $(s).hidden = s !== stage;
  isBuilding = stage === "working" && step === 2;
  if (step !== undefined) {
    [...$("steps").children].forEach((li, i) => {
      li.classList.toggle("past", i < step);
      if (i === step) li.setAttribute("aria-current", "step");
      else li.removeAttribute("aria-current");
    });
  }
  document.title = PAGE_TITLE;
  stayAwake(stage === "working");
  // Takes keyboard and screen reader along to what changed.
  $(`${stage}-title`).focus();
}

const PAGE_TITLE = document.title;

function size(bytes) {
  if (bytes < 1e6) return `${Math.max(1, Math.round(bytes / 1e3))} KB`;
  return bytes < 1e9 ? `${Math.round(bytes / 1e6)} MB` : `${(bytes / 1e9).toFixed(1)} GB`;
}

function timeLeft(seconds) {
  if (seconds < 50) return "less than a minute left";
  const minutes = Math.ceil(seconds / 60);
  return minutes === 1 ? "about a minute left" : `about ${minutes} minutes left`;
}

function startProgress(title, text) {
  $("working-title").textContent = title;
  $("working-text").textContent = text;
  $("bar").removeAttribute("value");
  $("amount").textContent = "Starting";
  $("said").textContent = "";
  const start = performance.now();
  let told = 0;
  return (done, total) => {
    const share = total ? done / total : 1;
    const percent = Math.floor(share * 100);
    const seconds = (performance.now() - start) / 1000;
    $("bar").value = share;
    let line = `${percent}% (${size(done)} of ${size(total)})`;
    if (seconds > 5 && share > 0.02 && share < 1) line += `, ${timeLeft((seconds / share) * (1 - share))}`;
    $("amount").textContent = line;
    document.title = `${percent}% - ${PAGE_TITLE}`;
    // Read aloud, so not at every step.
    if (percent >= told + 20) {
      told = percent - (percent % 20);
      $("said").textContent = `${told}%`;
    }
  };
}

const progress = (done, total) => progress.show?.(done, total);

function list(element, lines, className) {
  for (const line of lines) {
    const li = document.createElement("li");
    li.textContent = line;
    if (className) li.className = className;
    element.append(li);
  }
}

async function check() {
  await job?.stop();
  const checking = () => {
    progress.show = startProgress("Checking your copy", "Reading every file and comparing it with what the disc should hold. This takes a minute or two.");
  };
  const mine = (job = new Job(dump, progress, () => {
    if (job === mine) progress.show = startProgress("Reading your file", "This browser can only work on a copy of it, on your disk. The copy is removed at the end.");
    return () => job === mine && checking();
  }));
  isKeyWanted = false;
  checking();
  show("working", 1);
  try {
    const { disc, notes, goodNotes } = await mine.check();
    if (job !== mine) return;
    $("disc").textContent = disc;
    $("notes").replaceChildren();
    list($("notes"), goodNotes, "good");
    list($("notes"), notes);
    $("ready-problem").textContent = "";
    show("ready");
    // This player has the right disc, so this is needed soon. A failure is told when it is.
    loadOwn().catch(() => {});
  } catch (e) {
    if (job === mine) fail(e, "check");
  }
}

const isImage = () => $("as-image").checked;

function showKind() {
  if ($("where-folder")) {
    $("where-folder").hidden = isImage();
    $("where-image").hidden = !isImage();
  }
  $("ready-problem").textContent = "";
}

// A computer that falls asleep in the middle takes the work with it. Not every browser can stop that, and none has to.
let awake;
async function stayAwake(yes) {
  try {
    if (!yes) return void (await (await awake)?.release());
    awake = navigator.wakeLock?.request("screen");
    await awake;
  } catch {
    awake = undefined;
  }
}

async function build() {
  $("ready-problem").textContent = "";
  const mine = job;
  const forImage = isImage();
  let save;
  $("build").disabled = true;
  try {
    save = await openSave(forImage);
    if (save) {
      $("loading-own").hidden = false;
      await loadOwn();
    } else $("ready-problem").textContent = "Nothing was started. Press the button again, pick a folder, and say yes if the browser asks whether this page may save changes there.";
  } catch (e) {
    await save?.abandon();
    save = null;
    $("ready-problem").textContent = e instanceof Problem ? e.message : `The browser couldn't save there (${e.message}). Pick another folder.`;
  } finally {
    $("loading-own").hidden = true;
    $("build").disabled = false;
  }
  // The player closed the window that asks for a folder, or chose another file while it was open.
  if (!save) return;
  if (job !== mine) return save.abandon();
  progress.show = startProgress("Making your Xbox files", "This takes a few minutes. Leave this page open, and don't let the computer sleep.");
  show("working", 2);
  try {
    finish(await mine.build(save, forImage ? await ownForImage() : null), forImage);
  } catch (e) {
    if (job === mine) fail(e, "build");
  }
}

function finish({ files, root, folder, name, count, skipped }, forImage) {
  $("done-title").textContent = forImage ? "Your Xbox ISO is ready" : "Your files are ready";
  $("done-text").textContent = files
    ? "Save this file now, and keep the page open until you have it:"
    : forImage ? `It is where you saved it: ${name}.` : `Look in the folder "${folder}": there is a new folder "${name}" in it, with everything the Xbox needs.`;
  $("copy-files").hidden = forImage;
  $("copy-image").hidden = !forImage;
  $("skipped").hidden = !skipped.length;
  $("skipped").textContent = `Left out on purpose, because only the Wii uses them: ${skipped.join(", ")} (${skipped.length} in all).`;
  $("downloads").replaceChildren();
  unsaved = 0;
  for (const { name, size: bytes, url } of files ?? []) {
    unsaved++;
    const a = document.createElement("a");
    a.href = url;
    a.download = name;
    a.className = "button";
    a.textContent = `Save ${name} (${size(bytes)})`;
    a.onclick = () => {
      if (!a.classList.contains("quiet")) unsaved--;
      a.classList.add("quiet");
      a.textContent = `Save ${name} again (${size(bytes)})`;
    };
    const li = document.createElement("li");
    li.append(a);
    $("downloads").append(li);
  }
  $("root").textContent = root;
  $("count").textContent = count;
  show("done");
}

const TITLES = { check: "This file can't be used", build: "Your files couldn't be made", key: "Turn this file into an .rvz first", pick: "That can't be used" };

function fail({ message, key, bug, saving }, during) {
  job?.stop();
  job = null;
  isKeyWanted = !!key;
  $("problem-title").textContent = TITLES[key ? "key" : during];
  $("problem-text").textContent = message;
  $("give-key").hidden = !key;
  // Without a key there is nothing wrong yet, only one more step. With one, the message is about it.
  $("problem-text").hidden = !!key && !dump?.key;
  $("with-key").open = !!key && !!dump?.key;
  $("key-text").value = $("key-problem").textContent = "";
  // Messages about the dump already say what to do next.
  $("problem-next").textContent = bug
    ? "Your disc is most likely fine: this is a fault in the tool. Look for a newer Galaxy-Box, or report the message above."
    : saving
      ? "Nothing was left behind."
      : "";
  $("again").hidden = !!key || !dump;
  $("another").classList.toggle("quiet", !key && !!dump);
  $("another").textContent = key ? "Choose the .rvz file" : "Choose another file";
  show("problem", during === "build" ? 2 : during === "pick" ? 0 : 1);
}

function choose(found) {
  if (found.maybeKey && isKeyWanted && dump) {
    dump = { ...dump, key: found.image };
  } else {
    dump = found;
  }
  check();
}

// A pasted key goes the same way as one from a file.
function useKey() {
  const text = $("key-text").value;
  // The same as Key::from_file() in the core, so that a slip of the mouse is answered at once and the text stays to be corrected.
  const digits = text.split(/[\s,;:\-\ufeff]+/).map((piece) => piece.replace(/^0x/i, "")).join("");
  if (!/^[0-9a-f]{32}$/i.test(digits)) {
    const strange = /[^0-9a-f]/i.test(digits);
    $("key-problem").textContent = !digits ? "Paste the key into the field first."
      : strange ? "That isn't a key: it has other characters in it than 0 to 9 and A to F."
        : `That isn't a whole key: it has ${digits.length} characters instead of 32.`;
    return;
  }
  dump = { ...dump, key: new Blob([digits]) };
  $("key-text").value = "";
  check();
}

function restart(text) {
  job?.stop();
  unsaved = 0;
  job = null;
  dump = null;
  isKeyWanted = false;
  $("choose-note").textContent = text;
  show("choose");
}

async function chosen(getting) {
  try {
    choose(await getting);
  } catch (e) {
    dump = null;
    fail(e instanceof Problem ? e : { message: String(e.message || e) }, "pick");
  }
}

const isBusy = () => !$("working").hidden;

function start() {
  $("too-old").remove();
  $("tool").hidden = false;
  if (JSON.parse(embedded("test-dol"))) $("test-page").hidden = false;
  for (const e of document.querySelectorAll(savesToFolder() ? ".if-downloads" : ".if-folder")) e.remove();

  $("pick-file").onclick = () => $("file").click();
  $("pick-folder").onclick = () => $("folder").click();
  $("add-key").onclick = () => $("key").click();
  for (const place of document.querySelectorAll(".dolphin")) place.append($("dolphin").content.cloneNode(true));
  $("use-key").onclick = useKey;
  $("key-text").onkeydown = (e) => e.key === "Enter" && useKey();
  $("file").onchange = $("folder").onchange = (e) => e.target.files.length && chosen((async () => fromInput(e.target))());
  $("key").onchange = (e) => {
    const [key] = e.target.files;
    e.target.value = "";
    if (key) {
      dump = { ...dump, key };
      check();
    }
  };
  $("again").onclick = check;
  $("restart").onclick = $("not-this").onclick = () => restart("");
  $("another").onclick = () => (isKeyWanted ? $("file").click() : restart(""));
  $("build").onclick = build;
  $("as-files").onchange = $("as-image").onchange = showKind;
  $("pack-only").hidden = hasOwn();
  // Without Galaxy-Box there is nothing to start an ISO with, and nothing to update.
  $("kinds").hidden = $("update").hidden = $("extras").hidden = !hasOwn();
  $("get-update").onclick = async () => {
    $("update-problem").textContent = "";
    $("get-update").disabled = true;
    let zip;
    try {
      zip = await zipOfOwn();
    } catch (e) {
      return void ($("update-problem").textContent = e.message);
    } finally {
      $("get-update").disabled = false;
    }
    const a = document.createElement("a");
    a.href = URL.createObjectURL(zip);
    a.download = `${FOLDER_NAME} update.zip`;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 60_000);
  };
  showKind();
  if (!savesToFolder()) clearPlaces();
  $("cancel").onclick = () => restart("Cancelled. Nothing was saved.");

  // Anywhere on the page: a file dropped beside the target would otherwise replace the page.
  let inside = 0;
  const mark = (on) => $("drop").classList.toggle("over", on && !isBusy());
  addEventListener("dragenter", (e) => (e.preventDefault(), inside++, mark(true)));
  addEventListener("dragleave", () => mark(--inside > 0));
  addEventListener("dragover", (e) => {
    e.preventDefault();
    e.dataTransfer.dropEffect = isBusy() ? "none" : "copy";
  });
  addEventListener("drop", (e) => {
    e.preventDefault();
    inside = 0;
    mark(false);
    if (!isBusy()) chosen(fromDrop(e.dataTransfer));
  });
  addEventListener("beforeunload", (e) => {
    if (isBuilding || unsaved) e.preventDefault();
  });
}

start();
