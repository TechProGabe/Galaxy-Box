//! `gxprep check` and `gxprep manifest`.

use std::fs::{self, File, OpenOptions};
use std::io::{self, IsTerminal, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

use gxprep_core::disc::{
    validate, Disc, DiscError, Folder, Found, Input, Key, Progress, ReadAt, Report, Target,
};

use crate::Error;

#[derive(Default)]
pub struct Options {
    pub input: PathBuf,
    pub key: Option<PathBuf>,
    pub unchecked: bool,
}

pub fn check(options: &Options, out: &mut dyn Write) -> Result<(), Error> {
    let (disc, report) = run(options)?;
    describe(&disc, &report, out)?;
    writeln!(out, "ok")?;
    Ok(())
}

pub fn manifest(options: &Options, to: &Path, out: &mut dyn Write) -> Result<(), Error> {
    if to.exists() {
        return Err(format!(
            "{} exists already. Remove it or pick another name",
            to.display()
        )
        .into());
    }
    let (disc, report) = run(options)?;
    describe(&disc, &report, out)?;
    if !report.proven && !options.unchecked {
        return Err("this dump can't be checked against the disc's own hashes, so it can't be the reference for \
                    everyone else's. Use an unmodified disc image, not a folder"
            .into());
    }
    let json = report.manifest(&disc).to_json();
    let failed = |e: io::Error| format!("{}: {e}", to.display());
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(to)
        .map_err(failed)?;
    file.write_all(json.as_bytes()).map_err(failed)?;
    writeln!(out, "wrote {}", to.display())?;
    Ok(())
}

/// Opens a dump and checks all of it.
pub(crate) fn run(options: &Options) -> Result<(Disc, Report), Error> {
    let key = options.key.as_deref().map(read_key).transpose()?;
    let target = if options.unchecked {
        let found = Found::open(open(&options.input)?)?;
        Target {
            disc_id: found.info().id.clone(),
            main_dol: None,
            image: None,
            manifest: None,
        }
    } else {
        Target::rmge01()?
    };
    let mut shown = Percent::default();
    let result = validate(
        open(&options.input)?,
        key.as_ref(),
        &target,
        &mut |p: Progress| shown.show("checking", p.done, p.total),
    );
    shown.clear();
    Ok(result?)
}

/// Whether a folder is from Dolphin's Extract Entire Disc, and not just any folder with files.
pub(crate) fn is_extracted_disc(folder: &Path) -> Result<bool, Error> {
    match Found::open(open(folder)?) {
        Ok(_) => Ok(true),
        Err(DiscError::NotAnExtractedDisc) => Ok(false),
        Err(e) => Err(e.into()),
    }
}

/// Progress on the terminal, when there is one.
#[derive(Default)]
pub(crate) struct Percent(Option<u64>);

impl Percent {
    pub fn show(&mut self, what: &str, done: u64, total: u64) {
        let percent = done * 100 / total.max(1);
        if io::stderr().is_terminal() && self.0.replace(percent) != Some(percent) {
            eprint!("\r{what} {percent}% ");
        }
    }

    pub fn clear(&mut self) {
        if self.0.take().is_some() {
            eprint!("\r                 \r");
        }
    }
}

pub(crate) fn describe(disc: &Disc, report: &Report, out: &mut dyn Write) -> io::Result<()> {
    let info = disc.info();
    let bytes: u64 = disc.files().iter().map(|f| f.size as u64).sum();
    let (title, id, revision) = (&info.title, &info.id, info.revision);
    writeln!(out, "{title} ({id}, revision {revision}), {}", info.format)?;
    writeln!(out, "{} files, {bytes} bytes", disc.files().len())?;
    for note in &report.notes {
        writeln!(out, "note: {note}")?;
    }
    Ok(())
}

pub(crate) fn read_key(path: &Path) -> Result<Key, Error> {
    let failed = |e: io::Error| format!("{}: {e}", path.display());
    let mut contents = Vec::new();
    // Far more than a key, so that a wrong file is refused instead of cut to fit.
    let file = File::open(path).map_err(failed)?;
    file.take(4096).read_to_end(&mut contents).map_err(failed)?;
    Ok(Key::from_file(&contents)?)
}

pub(crate) fn open(path: &Path) -> Result<Input, Error> {
    let failed = |e: io::Error| format!("{}: {e}", path.display());
    if path.is_dir() {
        return Ok(Input::Folder(Box::new(DiskFolder {
            root: path.to_path_buf(),
            open: None,
        })));
    }
    let file = File::open(path).map_err(failed)?;
    Ok(Input::Image(Box::new(DiskFile(file))))
}

struct DiskFile(File);

impl ReadAt for DiskFile {
    fn size(&mut self) -> io::Result<u64> {
        Ok(self.0.metadata()?.len())
    }

    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        self.0.seek(SeekFrom::Start(offset))?;
        self.0.read_exact(buf)
    }
}

struct DiskFolder {
    root: PathBuf,
    /// The last file read: big files are read in many pieces.
    open: Option<(String, File)>,
}

impl Folder for DiskFolder {
    fn list(&mut self) -> io::Result<Vec<(String, u64)>> {
        let mut files = Vec::new();
        let mut folders = vec![(self.root.clone(), String::new())];
        while let Some((folder, prefix)) = folders.pop() {
            for item in fs::read_dir(folder)? {
                let item = item?;
                // A name that isn't Unicode isn't from the disc.
                let Some(name) = item.file_name().to_str().map(|n| format!("{prefix}{n}")) else {
                    continue;
                };
                let kind = item.file_type()?;
                if kind.is_dir() {
                    folders.push((item.path(), name + "/"));
                } else if kind.is_file() {
                    files.push((name, item.metadata()?.len()));
                }
            }
        }
        Ok(files)
    }

    fn read_at(&mut self, path: &str, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        let file = match &mut self.open {
            Some((p, f)) if p == path => f,
            slot => {
                let f = File::open(self.root.join(path))?;
                &mut slot.insert((path.to_string(), f)).1
            }
        };
        file.seek(SeekFrom::Start(offset))?;
        file.read_exact(buf)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    /// The smallest folder that passes for an extracted disc: one file, and a program that is only its header.
    fn extracted(name: &str) -> PathBuf {
        let root = std::env::temp_dir().join(format!("gxprep-{}-{name}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("DATA/sys")).unwrap();
        fs::create_dir_all(root.join("DATA/files/Sub")).unwrap();
        let mut boot = vec![0; 0x440];
        boot[..6].copy_from_slice(b"TEST01");
        boot[0x18..0x1C].copy_from_slice(&0x5D1C_9EA3u32.to_be_bytes());
        boot[0x20..0x29].copy_from_slice(b"Test disc");
        let mut fst = Vec::new();
        for words in [[1 << 24, 0, 3], [1 << 24, 0, 3], [4, 0, 5]] {
            words.iter().for_each(|w: &u32| fst.extend(w.to_be_bytes()));
        }
        fst.extend(b"Sub\0a.bin\0\0\0");
        boot[0x428..0x42C].copy_from_slice(&(fst.len() as u32 / 4).to_be_bytes());
        let mut dol = vec![0; 0x100];
        dol[2] = 1;
        fs::write(root.join("DATA/sys/boot.bin"), boot).unwrap();
        fs::write(root.join("DATA/sys/fst.bin"), fst).unwrap();
        fs::write(root.join("DATA/sys/main.dol"), dol).unwrap();
        fs::write(root.join("DATA/files/Sub/a.bin"), "hello").unwrap();
        root
    }

    #[test]
    fn manifest_of_a_folder() {
        let root = extracted("manifest");
        let to = root.join("out.json");
        let mut options = Options {
            input: root.clone(),
            unchecked: true,
            ..Options::default()
        };
        let mut said = Vec::new();
        manifest(&options, &to, &mut said).unwrap();
        let json = fs::read_to_string(&to).unwrap();
        // SHA-1 of "hello".
        let line = r#"{"path": "Sub/a.bin", "size": 5, "sha1": "aaf4c61ddcc5e8a2dabede0f3b482cd9aea9434d"}"#;
        assert!(json.contains(line), "{json}");
        let said = String::from_utf8(said).unwrap();
        assert!(said.contains("Test disc (TEST01, revision 0)"), "{said}");
        assert!(said.contains("no list of the disc's files yet"), "{said}");

        let again = manifest(&options, &to, &mut Vec::new()).unwrap_err();
        assert!(again.to_string().contains("exists already"), "{again}");
        options.unchecked = false;
        let wrong = check(&options, &mut Vec::new()).unwrap_err();
        assert!(
            wrong
                .to_string()
                .contains("different game: Test disc (TEST01)"),
            "{wrong}"
        );
        fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn key_files() {
        let root = extracted("key");
        let path = root.join("k");
        fs::write(&path, [0; 1023]).unwrap();
        let options = Options {
            input: root.clone(),
            key: Some(path),
            unchecked: false,
        };
        let e = check(&options, &mut Vec::new()).unwrap_err();
        assert!(
            matches!(e.downcast_ref(), Some(DiscError::BadKeyFile)),
            "{e}"
        );
        fs::remove_dir_all(root).unwrap();
    }
}
