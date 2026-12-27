//! `gxfixture`: writes a made-up game pack for tests.

use std::fs::{self, File, OpenOptions};
use std::io::{self, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::process::ExitCode;

use gxfixture::{disc_image, make, Size};
use gxprep_core::pack::format::part_extension;
use gxprep_core::pack::sha1::hex;
use gxprep_core::pack::PartSink;

const USAGE: &str = "\
Makes a Galaxy-Box pack without any game data, for tests.

gxfixture [--size tiny|stage|loud|colors] [--disc] <out folder>

Writes GALAXY.GXP, GALAXY.001 and manifest.txt, which lists every file in the pack. The size is `tiny` unless given.
--disc also writes disc.rvz, the made-up disc that the pack was made from.";

/// Parts in a folder.
struct Parts(PathBuf);

impl PartSink for Parts {
    fn write_at(&mut self, part: u32, offset: u64, data: &[u8]) -> io::Result<()> {
        let first = self.0.join("GALAXY.GXP");
        let path = match part {
            0 => first,
            n => first.with_extension(part_extension(n)),
        };
        let mut file: File = OpenOptions::new()
            .write(true)
            .create(true)
            .truncate(false)
            .open(path)?;
        file.seek(SeekFrom::Start(offset))?;
        file.write_all(data)
    }
}

/// Removes a pack that an earlier run left, and nothing else.
fn clear(folder: &Path) -> io::Result<()> {
    fs::create_dir_all(folder)?;
    let ours = |name: &str| {
        name == "GALAXY.GXP"
            || name == "manifest.txt"
            || name == "disc.rvz"
            || name
                .strip_prefix("GALAXY.")
                .is_some_and(|e| e.len() == 3 && e.bytes().all(|b| b.is_ascii_digit()))
    };
    // Only a folder with a manifest of this tool: a player's pack has the same names.
    let made_here = fs::read_to_string(folder.join("manifest.txt"))
        .is_ok_and(|m| m.starts_with("# Galaxy-Box test pack"));
    for item in fs::read_dir(folder)? {
        let item = item?;
        if item.file_name().to_str().is_some_and(ours) {
            if !made_here {
                let what = format!("{} is there and not from this tool", item.path().display());
                return Err(io::Error::new(io::ErrorKind::AlreadyExists, what));
            }
            fs::remove_file(item.path())?;
        }
    }
    Ok(())
}

fn run() -> Result<(), String> {
    let (mut size, mut disc, mut out) = (Size::Tiny, false, None);
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        match a.as_str() {
            "--size" => {
                let name = args.next().unwrap_or_default();
                let found = Size::ALL.into_iter().find(|s| s.name() == name);
                size = found.ok_or(format!("no size '{name}'\n\n{USAGE}"))?;
            }
            "--disc" => disc = true,
            "-h" | "--help" => {
                println!("{USAGE}");
                return Ok(());
            }
            _ if out.is_none() && !a.starts_with('-') => out = Some(PathBuf::from(a)),
            _ => return Err(format!("unexpected '{a}'\n\n{USAGE}")),
        }
    }
    let out = out.ok_or(USAGE)?;
    let failed = |e: io::Error| format!("{}: {e}", out.display());
    clear(&out).map_err(failed)?;
    // First, so that a run that fails halfway can be cleared away by the next.
    fs::write(
        out.join("manifest.txt"),
        "# Galaxy-Box test pack, not finished\n",
    )
    .map_err(failed)?;
    if disc {
        fs::write(out.join("disc.rvz"), disc_image(size)?).map_err(failed)?;
    }
    let (made, _) = make(size, Parts(out.clone()))?;
    fs::write(out.join("manifest.txt"), made.manifest(size)).map_err(failed)?;
    let s = &made.summary;
    println!(
        "{}: {} files, {} KiB, root {}",
        size.name(),
        s.files,
        s.bytes / 1024,
        hex(&s.root)
    );
    if !made.skipped.is_empty() {
        println!("{} files left out on purpose:", made.skipped.len());
        for (path, why) in &made.skipped {
            println!("  {path}: {why}");
        }
    }
    Ok(())
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("gxfixture: {e}");
            ExitCode::FAILURE
        }
    }
}
