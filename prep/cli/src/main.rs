//! `gxprep`: the prep library on the command line, for CI and developers. Players use the web page.

mod files;
mod pack;

use std::io::{self, Write};
use std::path::PathBuf;
use std::process::ExitCode;

use gxprep_core::pack::sha1::hex;

const USAGE: &str = "\
gxprep pack [options] <folder> <out folder>   convert a folder and write GALAXY.GXP, GALAXY.001, ...
gxprep list <pack>                            files in the pack, in data order
gxprep verify <pack>                          check every chunk; names the damaged ones and their files
gxprep root <pack>                            print the root hash

<pack> is GALAXY.GXP or the folder it is in.

Options for pack:
  --raw               store files as they are, typed raw. For test packs: the game can't use them
  --scenes <file>     lines of \"<scene number> <path>\", in load order
  --disc-id <id>      default RMGE01
  --part-mib <n>      data per part, 1 to 1936 (default). Doesn't change the root hash
";

/// A message for the user.
pub type Error = Box<dyn std::error::Error>;

enum Command {
    Pack(pack::Options),
    List(PathBuf),
    Verify(PathBuf),
    Root(PathBuf),
    Help,
}

fn main() -> ExitCode {
    let command = match parse(std::env::args_os().skip(1)) {
        Ok(c) => c,
        Err(e) => {
            eprintln!("gxprep: {e}\n\n{USAGE}");
            return ExitCode::from(2);
        }
    };
    match run(command) {
        Ok(true) => ExitCode::SUCCESS,
        Ok(false) => ExitCode::FAILURE,
        // `gxprep list pack | head` is not a failure.
        Err(e) if is_broken_pipe(&e) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("gxprep: {e}");
            ExitCode::FAILURE
        }
    }
}

fn is_broken_pipe(e: &Error) -> bool {
    e.downcast_ref::<io::Error>()
        .is_some_and(|e| e.kind() == io::ErrorKind::BrokenPipe)
}

fn parse(args: impl Iterator<Item = std::ffi::OsString>) -> Result<Command, Error> {
    let mut args = args;
    let command = args.next().ok_or("no command given")?;
    let mut paths = Vec::new();
    let mut options = pack::Options::default();
    let is_pack = command == "pack";
    while let Some(arg) = args.next() {
        let text = arg.to_str().unwrap_or_default();
        if !text.starts_with("--") {
            paths.push(PathBuf::from(arg));
            continue;
        }
        let mut value = || args.next().ok_or(format!("{text} needs a value"));
        match text {
            "--raw" if is_pack => options.raw = true,
            "--scenes" if is_pack => options.scenes = Some(value()?.into()),
            "--disc-id" if is_pack => {
                options.writer.disc_id = value()?.to_string_lossy().into_owned();
            }
            "--part-mib" if is_pack => {
                let mib: u32 = value()?.to_string_lossy().parse()?;
                options.writer.part_data_bytes = mib as u64 * (1 << 20);
            }
            _ => return Err(format!("unknown option {text}").into()),
        }
    }
    let mut paths = paths.into_iter();
    let mut path = |what: &str| paths.next().ok_or(format!("missing {what}"));
    let parsed = match command.to_str().unwrap_or_default() {
        "pack" => {
            options.input = path("input folder")?;
            options.output = path("output folder")?;
            Command::Pack(options)
        }
        "list" => Command::List(path("pack")?),
        "verify" => Command::Verify(path("pack")?),
        "root" => Command::Root(path("pack")?),
        "help" | "--help" | "-h" => return Ok(Command::Help),
        other => return Err(format!("unknown command {other}").into()),
    };
    match paths.next() {
        Some(extra) => Err(format!("unexpected {}", extra.display()).into()),
        None => Ok(parsed),
    }
}

/// `Ok(false)` means the command ran and found a damaged pack.
fn run(command: Command) -> Result<bool, Error> {
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut good = true;
    match command {
        Command::Help => out.write_all(USAGE.as_bytes())?,
        Command::Pack(options) => {
            let s = pack::run(&options)?;
            writeln!(out, "root {}", hex(&s.root))?;
            writeln!(
                out,
                "{} files, {} parts, {} bytes",
                s.files, s.parts, s.bytes
            )?;
        }
        Command::Root(path) => {
            let pack = files::open(&path)?;
            writeln!(out, "{}", hex(pack.root()))?;
        }
        Command::List(path) => {
            let pack = files::open(&path)?;
            for s in pack.scenes() {
                writeln!(
                    out,
                    "scene {}: {} files, {} KiB",
                    s.scene,
                    s.file_count,
                    s.sector_count as u64 * 2
                )?;
            }
            writeln!(out, "{:>12} {:>10} {:<12} path", "offset", "size", "type")?;
            for (name, e) in pack.files_in_data_order() {
                let kind = e
                    .kind
                    .name()
                    .map_or(format!("type-{}", e.kind.0), Into::into);
                let (offset, size) = (e.offset(), e.stored_size);
                writeln!(out, "{offset:>12} {size:>10} {kind:<12} {name}")?;
            }
        }
        Command::Verify(path) => {
            let mut pack = files::open(&path)?;
            let bad = pack.verify(&mut |_| {})?;
            for b in &bad {
                writeln!(
                    out,
                    "damaged: chunk {} ({}, 1 MiB at offset {})",
                    b.chunk,
                    files::part_path(&path, b.part).display(),
                    b.offset
                )?;
                for f in &b.files {
                    writeln!(out, "  {f}")?;
                }
            }
            let total = pack.chunk_count();
            if bad.is_empty() {
                writeln!(out, "ok: {total} chunks, root {}", hex(pack.root()))?;
            } else {
                writeln!(
                    out,
                    "{} of {total} chunks damaged. Copy those parts again",
                    bad.len()
                )?;
                good = false;
            }
        }
    }
    out.flush()?;
    Ok(good)
}
