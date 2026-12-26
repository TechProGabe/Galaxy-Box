// The page: one stage visible at a time.

const $ = (id) => document.getElementById(id);
const STAGES = ["choose", "working", "ready", "done", "problem"];
const STEP = { choose: 0, ready: 2, done: 3 };

let job = null;
let dump = null; // what was chosen, to check it again with a key
let isKeyWanted = false;
let isBuilding = false;
let program = null; // what is in the player's default.xbe, for an Xbox ISO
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
    progress.show = startProgress("Checking your dump", "Reading every file and comparing it with what the disc should hold. A full dump takes a few minutes.");
  };
  const mine = (job = new Job(dump, progress, () => {
    if (job === mine) progress.show = startProgress("Copying your dump", "This browser can only work on a copy of it, on your disk. The copy is removed at the end.");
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
  } catch (e) {
    if (job === mine) fail(e, "check");
  }
}

const isImage = () => $("as-image").checked;

// The Xbox ISO needs a file more before it can start.
function showKind() {
  $("program-row").hidden = !isImage();
  $("build").disabled = isImage() && !program;
  $("ready-problem").textContent = "";
}

// What tools/ and cmake/ put into every default.xbe of ours.
const TITLE_ID = 0x47580001;

async function pickProgram(file) {
  program = null;
  let isOurs = false, bytes;
  try {
    // Nothing for an Xbox is bigger than its memory.
    bytes = file.size <= 64 << 20 ? await file.arrayBuffer() : new ArrayBuffer(0);
    const head = new DataView(bytes);
    // "XBEH", and in the certificate, which says where it is, the title's number.
    const certificate = head.getUint32(0x118, true) - head.getUint32(0x104, true);
    isOurs = head.getUint32(0) === 0x58424548 && head.getUint32(certificate + 8, true) === TITLE_ID;
  } catch {
    // Too short, or not readable: the same to the player.
  }
  if (isOurs) program = new Uint8Array(bytes);
  $("program-name").textContent = isOurs ? "Good, that is Galaxy-Box." : "";
  showKind();
  if (!isOurs) $("ready-problem").textContent = `${file.name} isn't Galaxy-Box's default.xbe. It is in the folder that you got with this page.`;
}

async function build() {
  $("ready-problem").textContent = "";
  const mine = job;
  const forImage = isImage();
  let save;
  $("build").disabled = true;
  try {
    save = await openSave(forImage);
  } catch (e) {
    $("ready-problem").textContent = e instanceof Problem ? e.message : `The browser couldn't open that folder (${e.message}). Pick another one.`;
  } finally {
    $("build").disabled = isImage() && !program;
  }
  // The player closed the window that asks for a folder, or chose another dump while it was open.
  if (!save) return;
  if (job !== mine) return save.abandon();
  progress.show = startProgress(forImage ? "Building the Xbox ISO" : "Building the game pack", "Converting the game's files for the Xbox. Leave this page open, and keep the computer awake.");
  show("working", 2);
  try {
    finish(await mine.build(save, forImage ? program : null), forImage);
  } catch (e) {
    if (job === mine) fail(e, "build");
  }
}

function finish({ files, root, folder, count, skipped }, forImage) {
  const toFolder = folder !== undefined;
  $("done-title").textContent = forImage ? "Your Xbox ISO is ready" : "Your game pack is ready";
  $("done-text").textContent = !toFolder
    ? files.length > 1
      ? "One step is left: save each file below. Nothing has to be put together: the Xbox reads them as they are. Keep this page open until you have them all."
      : "One step is left: save the file below. Keep this page open until you have it."
    : forImage
      ? `${IMAGE_NAME} is in the folder ${folder}.`
      : `The pack is in the folder ${folder}. Every file in it whose name starts with GALAXY belongs to it.`;
  $("copy-files").hidden = forImage;
  $("copy-image").hidden = !forImage;
  $("skipped").hidden = !skipped.length;
  $("skipped").textContent = `Left out on purpose, because only the Wii uses them: ${skipped.join(", ")} (${skipped.length} in all).`;
  $("downloads").replaceChildren();
  unsaved = 0;
  if (!toFolder) {
    unsaved = files.length;
    for (const { name, size: bytes, url } of files) {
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
  }
  $("root").textContent = root;
  $("count").textContent = count;
  show("done");
}

const TITLES = { check: "This dump can't be used", build: "The pack couldn't be made", key: "A key file is needed", pick: "That can't be used" };

function fail({ message, key, bug, saving }, during) {
  job?.stop();
  job = null;
  isKeyWanted = !!key;
  $("problem-title").textContent = TITLES[key ? "key" : during];
  $("problem-text").textContent = message;
  // Messages about the dump already say what to do next.
  $("problem-next").textContent = bug
    ? "Your disc is most likely fine: this is a fault in the tool. Look for a newer Galaxy-Box, or report the message above."
    : saving
      ? "Nothing was left behind."
      : "";
  $("add-key").hidden = !key;
  $("again").hidden = !!key || !dump;
  $("another").classList.toggle("quiet", !!key);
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
  $("another").onclick = $("restart").onclick = $("not-this").onclick = () => restart("");
  $("build").onclick = build;
  $("as-files").onchange = $("as-image").onchange = showKind;
  $("pick-program").onclick = () => $("program").click();
  $("program").onchange = (e) => {
    const [file] = e.target.files;
    e.target.value = "";
    if (file) pickProgram(file);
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
