//! The report as Markdown. Numbers, words written here, paths and scrubbed messages: nothing else (see the module).

use std::collections::BTreeMap;
use std::fmt::Write;

use super::{Census, Checked, Split};

/// "Current scene" in `docs/memory.md`.
pub const SCENE_BUDGET: u64 = 23 << 20;
/// Paths listed under one error. The rest are counted.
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

fn table(out: &mut String, head: &[&str], rows: impl IntoIterator<Item = Vec<String>>) {
    let _ = writeln!(out, "| {} |", head.join(" | "));
    let _ = writeln!(out, "|{}", "---|".repeat(head.len()));
    for row in rows {
        let _ = writeln!(out, "| {} |", row.join(" | "));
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
            vec!["errors".into(), c.errors().to_string()],
        ],
    );

    let _ = writeln!(out, "## Source files\n");
    let _ = writeln!(out, "Everything converted, files inside archives included. Compressed files count with their unpacked size.\n");
    for (what, sums) in [("type", &c.log.types), ("top folder", &c.log.folders)] {
        let rows = sums
            .iter()
            .map(|(name, s)| vec![path(name), s.files.to_string(), s.bytes.to_string()]);
        table(out, &[what, "files", "bytes"], rows);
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

    let _ = writeln!(out, "## Skipped on purpose\n");
    let rows = c
        .skipped
        .iter()
        .map(|(p, bytes, why)| vec![path(p), bytes.to_string(), (*why).into()]);
    table(out, &["file", "bytes", "why"], rows);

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
        for p in paths.iter().take(PATHS) {
            let _ = writeln!(out, "- {}", path(p));
        }
        if paths.len() > PATHS {
            let _ = writeln!(out, "- and {} more", paths.len() - PATHS);
        }
        out.push('\n');
    }
    s
}
