//! The report as Markdown. Numbers, words written here, paths and scrubbed messages: nothing else (see the module).

use std::collections::BTreeMap;
use std::fmt::Write;

use super::sound::Stages;
use super::{Census, Checked, Split};

/// "Current scene" in `docs/memory.md`.
pub const SCENE_BUDGET: u64 = 23 << 20;
/// Paths listed under one error or rule. The rest are counted.
const PATHS: usize = 500;

/// A path in a code span. Nothing in it may end the span or the table cell.
fn path(p: &str) -> String {
    let plain: String = p
        .chars()
        .map(|c| match c {
            '`' => '\'',
            '|' => '/',
            c if c.is_control() => ' ',
            c => c,
        })
        .collect();
    format!("`{plain}`")
}

pub(super) fn table(out: &mut String, head: &[&str], rows: impl IntoIterator<Item = Vec<String>>) {
    let _ = writeln!(out, "| {} |", head.join(" | "));
    let _ = writeln!(out, "|{}", "---|".repeat(head.len()));
    for row in rows {
        let _ = writeln!(out, "| {} |", row.join(" | "));
    }
    out.push('\n');
}

fn list(out: &mut String, paths: &[String]) {
    for p in paths.iter().take(PATHS) {
        let _ = writeln!(out, "- {}", path(p));
    }
    if paths.len() > PATHS {
        let _ = writeln!(out, "- and {} more", paths.len() - PATHS);
    }
    out.push('\n');
}

fn share(bytes: u64) -> String {
    format!("{}%", (bytes * 100).div_ceil(SCENE_BUDGET))
}

/// A histogram in classes: up to each limit, then above the last.
fn classes(out: &mut String, what: &str, values: &BTreeMap<u32, u64>, limits: &[u32]) {
    let mut counts = vec![0; limits.len() + 1];
    for (value, n) in values {
        let class = limits.iter().position(|l| value <= l);
        counts[class.unwrap_or(limits.len())] += n;
    }
    let last = limits.last().copied().unwrap_or_default();
    let names = limits.iter().map(|l| format!("up to {l}"));
    let names = names.chain([format!("over {last}")]);
    let rows = names.zip(counts).map(|(name, n)| vec![name, n.to_string()]);
    table(out, &[what, "models"], rows);
}

/// Names of `GxbMeshShape.gx_attrs`.
fn attributes(bits: u32) -> String {
    let fixed = [(0, "mtxidx"), (9, "pos"), (10, "nrm"), (21, "nbt")];
    let mut names: Vec<String> = fixed
        .iter()
        .filter(|(bit, _)| bits & 1 << bit != 0)
        .map(|(_, name)| (*name).into())
        .collect();
    names.extend(
        (0..2)
            .filter(|i| bits & 1 << (11 + i) != 0)
            .map(|i| format!("clr{i}")),
    );
    names.extend(
        (0..8)
            .filter(|i| bits & 1 << (13 + i) != 0)
            .map(|i| format!("tex{i}")),
    );
    names.join(" ")
}

fn split(name: String, s: &Split) -> Vec<String> {
    let mut row = vec![name];
    row.extend([s.files, s.cpu, s.gpu, s.streamed].map(|v| v.to_string()));
    row
}

/// The console makes an effect when an emitter needs it. A scene has at most 512 emitters, so its pool never needs more than the sum of
/// the largest 512.
fn effects(out: &mut String, c: &Census) {
    if c.effects.is_empty() {
        return;
    }
    let _ = writeln!(out, "## Particle effects\n");
    let _ = writeln!(
        out,
        "In the file before packing, and at most while in use, with the game's objects. A scene has 256, 384 or 512 emitters.\n"
    );
    let mut used: Vec<_> = c.effects.iter().map(|e| e.1).collect();
    used.sort_unstable_by_key(|n| std::cmp::Reverse(*n));
    let count = used.len();
    let sum = |n: usize| used.iter().take(n).sum::<usize>().to_string();
    let rows = [
        ("effects", count.to_string()),
        (
            "bytes in the file",
            c.effects.iter().map(|e| e.0).sum::<usize>().to_string(),
        ),
        ("bytes if all were in use", sum(count)),
        ("the largest", sum(1)),
        ("the middle one", used[count / 2].to_string()),
        ("the 32 largest", sum(32)),
        ("the 256 largest", sum(256)),
        ("the 384 largest", sum(384)),
        ("the 512 largest", sum(512)),
    ];
    let rows = rows.into_iter().map(|(what, n)| vec![what.into(), n]);
    table(out, &["what", "number"], rows);
}

/// What less.rs counted.
fn less(out: &mut String, c: &Census) {
    let (kinds, n) = (&c.parts.less, &c.parts.normals);
    if kinds.iter().all(|k| k.0 == 0) {
        return;
    }
    let _ = writeln!(out, "## Less without a loss\n");
    let _ = writeln!(
        out,
        "Counted only, nothing is stored so. Whole files, each time one is on the disc; `tools/stage_parts.py` has the stages.\n"
    );
    let ways = [
        (
            "collision",
            "normals from two parts",
            "edges from their faces",
        ),
        (
            "joint animations",
            "times in one or two bytes",
            "no zero tangents, equal tracks once",
        ),
        (
            "tables",
            "equal columns once",
            "small numbers in small types",
        ),
    ];
    let rows = kinds.iter().zip(ways).map(|((count, l), (what, a, b))| {
        let number = |n: usize| n.to_string();
        vec![
            what.into(),
            number(*count),
            number(l.now),
            a.into(),
            number(l.first),
            b.into(),
            number(l.second),
        ]
    });
    let head = [
        "files", "number", "bytes", "first", "bytes", "also", "bytes",
    ];
    table(out, &head, rows);
    let rows = [
        ("normals", n.all),
        ("follow from two parts", n.two_parts),
        ("edges of one face, corrections up to 7 steps", n.edges[0]),
        ("up to 127", n.edges[1]),
        ("up to 32767", n.edges[2]),
        ("edges of several faces", n.of_several),
    ];
    let rows = rows.map(|(what, n)| vec![what.into(), n.to_string()]);
    table(out, &["what", "number"], rows);
}

/// The waves of each bank, and what the stages need of them.
fn sounds(out: &mut String, c: &Census) {
    let s = &c.sounds;
    let _ = writeln!(out, "## Samples\n");
    let _ = writeln!(
        out,
        "Converted bytes. Files that aren't as long as the wave table says: {}. Archives that could not be read: {}\n",
        s.disagree(),
        s.unreadable
    );
    let rows = s.files.iter().map(|f| {
        let bytes = s.size(f).map_or("missing".into(), |b| b.to_string());
        let mut row = vec![f.bank.to_string(), f.number.to_string(), path(&f.name)];
        row.extend([bytes, f.waves.to_string(), f.longest.to_string()]);
        row
    });
    table(
        out,
        &["bank", "file", "name", "bytes", "waves", "longest wave"],
        rows,
    );

    let _ = writeln!(out, "## Banks of instruments\n");
    let bad: Vec<_> = s.banks.iter().filter(|b| !b.wrong.is_empty()).collect();
    let _ = writeln!(
        out,
        "{} banks. {} say on the disc that they are shorter than they are; the converter put that right. {} have something behind their end, or not on a multiple of 4. The console's check goes by the same rules (src/sdk/ax/check.cpp). \
         Places count from the bank's start. Room: up to the next thing in the archive. Used: the end of the last thing that the game reads.\n",
        s.banks.len(),
        s.corrected,
        bad.len()
    );
    let rows = bad.iter().map(|b| {
        let parts = b
            .parts
            .iter()
            .map(|(name, at, size)| format!("{name} {at}+8+{size}"));
        let parts: Vec<_> = parts.collect();
        let mut row: Vec<_> = [b.number as usize, b.size, b.room, b.used, b.wrong.len()]
            .map(|n| n.to_string())
            .into();
        row.push(parts.join(", "));
        row
    });
    table(
        out,
        &["bank", "size", "room", "used", "wrong", "parts"],
        rows,
    );
    let rows = bad.iter().flat_map(|b| {
        b.wrong.iter().take(12).map(|w| {
            let mut row = vec![b.number.to_string(), w.what.clone()];
            let end = w.at + w.bytes;
            row.extend(
                [w.at, w.at % 4, w.bytes, end.saturating_sub(b.size)].map(|n| n.to_string()),
            );
            row
        })
    });
    table(
        out,
        &[
            "bank",
            "what (the first 12)",
            "place",
            "of 4",
            "bytes",
            "behind the end",
        ],
        rows,
    );

    let stages = Stages::read();
    let list = |banks: &mut dyn Iterator<Item = &u32>| {
        let names: Vec<_> = banks.map(u32::to_string).collect();
        names.join(" ")
    };
    let _ = writeln!(out, "## Samples of a stage against memory\n");
    let _ = writeln!(
        out,
        "From the game's own tables. Every stage also has the banks {} and one file of the player's bank, all counted here. The room is {} bytes (docs/audio.md). \
         Stages that need more still have every sound, but the long ones are read when they are played. Scenario `*`: all that have no line of their own.\n",
        list(&mut stages.always.iter()),
        stages.room
    );
    let rows = stages.needs(s).into_iter().map(|n| {
        let most = n.bytes[0].max(n.bytes[1]);
        let mut row = vec![n.stage.into(), n.scenarios.into()];
        row.push(list(&mut n.banks.iter()));
        row.extend(n.bytes.map(|b| b.to_string()));
        row.push(format!("{}%", (most * 100).div_ceil(stages.room)));
        row.push(match (n.missing, stages.fits(most)) {
            (0, true) => "yes".into(),
            (0, false) => "no".into(),
            (missing, _) => format!("{missing} banks missing"),
        });
        row
    });
    table(
        out,
        &[
            "stage",
            "scenario",
            "banks",
            "with Mario",
            "with Luigi",
            "of the room",
            "all fits",
        ],
        rows,
    );
}

pub(super) fn write(c: &Census, checked: Checked) -> String {
    let mut s = String::new();
    let out = &mut s;
    let yes = |b| if b { "yes" } else { "no" };
    let _ = writeln!(out, "# Census\n");
    let _ = writeln!(
        out,
        "Made by `gxprep census`. Numbers and file names only, no game content.\n"
    );
    let skipped: u64 = c.skipped.iter().map(|s| s.1).sum();
    table(
        out,
        &["", ""],
        [
            ["right disc (validate)", yes(checked.right_disc)]
                .map(String::from)
                .to_vec(),
            ["matches the disc's hashes", yes(checked.proven)]
                .map(String::from)
                .to_vec(),
            vec!["files on the disc".into(), c.disc.files.to_string()],
            vec!["bytes on the disc".into(), c.disc.bytes.to_string()],
            vec![
                "files skipped on purpose".into(),
                c.skipped.len().to_string(),
            ],
            vec!["bytes skipped on purpose".into(), skipped.to_string()],
            vec!["files left out of archives".into(), c.unused().to_string()],
            vec!["errors".into(), c.errors().to_string()],
        ],
    );

    let _ = writeln!(out, "## Source files\n");
    let _ = writeln!(out, "Everything converted, files inside archives included. Compressed files count with their unpacked size.\n");
    for (what, sums) in [("type", &c.log.types), ("top folder", &c.log.folders)] {
        let rows = sums.iter().map(|(name, s)| {
            let mut row = vec![path(name)];
            row.extend([s.files, s.bytes, s.largest].map(|n| n.to_string()));
            row
        });
        table(out, &[what, "files", "bytes", "largest"], rows);
    }

    let _ = writeln!(out, "## Converted files\n");
    let _ = writeln!(
        out,
        "Bytes. Streamed: movies and streamed music, never loaded whole.\n"
    );
    let mut total = Split::default();
    for k in c.kinds.values() {
        total.files += k.files;
        total.cpu += k.cpu;
        total.gpu += k.gpu;
        total.streamed += k.streamed;
    }
    let rows = c.kinds.iter().map(|(name, k)| split((*name).into(), k));
    let rows = rows.chain([split("total".into(), &total)]);
    table(out, &["pack type", "files", "CPU", "GPU", "streamed"], rows);

    let _ = writeln!(out, "## Textures\n");
    let _ = writeln!(
        out,
        "Each texture record. Size class: the longer side of level 0, as stored.\n"
    );
    let rows = c.textures.iter().map(|((gx, nv, side), sum)| {
        let mut row = vec![gx.to_string(), nv.to_string(), format!("up to {side}")];
        row.extend([sum.files.to_string(), sum.bytes.to_string()]);
        row
    });
    table(
        out,
        &["GX format", "stored", "size", "textures", "pixel bytes"],
        rows,
    );
    let _ = writeln!(out, "Records that did not parse: {}\n", c.bad_records);
    let _ = writeln!(
        out,
        "Textures that move another one, in every file that has them. They are never stored compressed. A layout's is a file of its own.\n"
    );
    let rows = c.log.movers.iter().map(|((kind, (gx, w, h)), n)| {
        vec![
            kind.to_string(),
            gx.to_string(),
            format!("{w}x{h}"),
            n.to_string(),
        ]
    });
    table(out, &["in", "GX format", "size", "textures"], rows);
    let _ = writeln!(
        out,
        "Of these, the ones that are drawn as a picture too: models, effects and layouts. They are stored twice, as a picture and as \
         offsets. Bytes of the second by scene: {}\n",
        c.both_in_scenes
            .iter()
            .map(|(scene, bytes)| format!("{scene}: {bytes}"))
            .collect::<Vec<_>>()
            .join(", ")
    );
    let rows = c.both.iter().map(|((kind, names), [picture, offsets])| {
        let names = [kind.as_str()].into_iter().chain(*names).map(String::from);
        let numbers = [picture.files, picture.bytes, offsets.bytes].map(|n| n.to_string());
        names.chain(numbers).collect()
    });
    table(
        out,
        &[
            "in",
            "GX format",
            "picture",
            "offsets",
            "textures",
            "picture bytes",
            "offsets bytes",
        ],
        rows,
    );
    let _ = writeln!(
        out,
        "Materials with one map that is drawn and also bends in the same draw: {} of models, {} of layouts. Effects never have one: \
         `src/sdk/particle/draw.cpp` gives the offsets a map of their own.\n",
        c.materials.drawn_and_bent_by, c.log.layouts_drawn_and_bent_by
    );
    let found = c.log.swapped.find();
    let _ = writeln!(
        out,
        "Animations of textures (.btp): {} tracks. {} of them put {} textures on a map that an indirect stage of a model in the same archive \
         reads; those are marked. {} pairs of an animation and a model in another archive could do the same, and are not marked: the list of bends has them. \
         Looked at: {} materials, {} of them with an indirect stage; {} tracks have their material in the same archive; {} files could not be read.\n",
        found.tracks,
        found.inside,
        found.textures,
        found.outside.len(),
        found.materials,
        found.bending,
        found.known,
        found.unread
    );

    let m = &c.models;
    let _ = writeln!(out, "## Models\n");
    let _ = writeln!(
        out,
        "Meshes: {}. Most vertices in one shape: {}. Meshes that could not be read: {}\n",
        m.count, m.largest_shape, m.unreadable
    );
    let powers = [100, 500, 1000, 2500, 5000, 10000, 20000, 50000];
    classes(out, "vertices", &m.vertices, &powers);
    classes(out, "batches", &m.batches, &[1, 2, 4, 8, 16, 32, 64]);
    classes(
        out,
        "draw matrices",
        &m.matrices,
        &[1, 4, 8, 16, 32, 64, 128],
    );
    let rows = m
        .batch_matrices
        .iter()
        .map(|(k, n)| vec![k.to_string(), n.to_string()]);
    table(out, &["matrices in a batch", "batches"], rows);
    let rows = m
        .attributes
        .iter()
        .map(|((bits, stride), (shapes, vertices))| {
            let mut row = vec![attributes(*bits), stride.to_string()];
            row.extend([shapes.to_string(), vertices.to_string()]);
            row
        });
    table(out, &["attributes", "stride", "shapes", "vertices"], rows);
    c.colors.report(out);

    let t = &c.materials;
    let _ = writeln!(out, "## Materials\n");
    let _ = writeln!(
        out,
        "Materials: {}. Distinct TEV states: {}. With fog: {}. With an alpha test: {}. Could not be read: {}\n",
        t.count,
        t.distinct(),
        t.fog,
        t.alpha_test,
        t.unreadable
    );
    for (what, counts) in [
        ("TEV stages", &t.stages),
        ("textures", &t.textures),
        ("indirect stages", &t.indirect),
        ("GX blend mode", &t.blend),
    ] {
        let rows = counts
            .iter()
            .map(|(k, n)| vec![k.to_string(), n.to_string()]);
        table(out, &[what, "materials"], rows);
    }

    let _ = writeln!(out, "## Archives against memory\n");
    let _ = writeln!(
        out,
        "Bytes in memory once loaded, list included. The budget for the current scene is {SCENE_BUDGET} bytes (docs/memory.md).\n"
    );
    let _ = writeln!(out, "Archives: {}. The largest:\n", c.archive_count);
    let rows = c.archives.iter().rev().map(|(all, p, cpu, gpu)| {
        let mut row = vec![path(p)];
        row.extend([cpu, gpu, all].map(u64::to_string));
        row.push(share(*all));
        row
    });
    table(out, &["archive", "CPU", "GPU", "both", "of a scene"], rows);

    effects(out, c);
    less(out, c);

    let _ = writeln!(out, "## Scenes against memory\n");
    let _ = writeln!(out, "Scenes as in the scene list given to the pack writer. Scene 0 is every file not in the list, not one scene's load.\n");
    let rows = c.scenes.iter().map(|(n, k)| {
        let mut row = split(n.to_string(), k);
        row.push(match n {
            0 => "-".into(),
            _ => share(k.cpu + k.gpu),
        });
        row
    });
    table(
        out,
        &["scene", "files", "CPU", "GPU", "streamed", "of a scene"],
        rows,
    );

    sounds(out, c);

    let _ = writeln!(out, "## Skipped on purpose\n");
    let rows = c
        .skipped
        .iter()
        .map(|(p, bytes, why)| vec![path(p), bytes.to_string(), (*why).into()]);
    table(out, &["file", "bytes", "why"], rows);

    let _ = writeln!(out, "## Left out of archives\n");
    let _ = writeln!(
        out,
        "Files inside archives that the game never asks for. `*` stands for any part of a name.\n"
    );
    let rows = c.log.unused.iter().map(|((rule, why), (paths, bytes))| {
        let mut row = vec![path(rule), paths.len().to_string(), bytes.to_string()];
        row.push((*why).into());
        row
    });
    table(out, &["rule", "files", "bytes", "why"], rows);
    for ((rule, _), (paths, _)) in &c.log.unused {
        // The rule itself says it for one file.
        if rule.contains('*') {
            let _ = writeln!(out, "### {} (paths: {})\n", path(rule), paths.len());
            list(out, paths);
        }
    }

    let _ = writeln!(out, "## Errors\n");
    let _ = writeln!(out, "By file type and message. `#` stands for a number.\n");
    if c.log.errors.is_empty() {
        let _ = writeln!(out, "None.");
    }
    for ((kind, converter, message), paths) in &c.log.errors {
        let by = match converter.as_str() {
            "" => String::new(),
            name => format!("{name}: "),
        };
        let head = format!("{}, {by}{message} (paths: {})", path(kind), paths.len());
        let _ = writeln!(out, "### {head}\n");
        list(out, paths);
    }
    s
}
