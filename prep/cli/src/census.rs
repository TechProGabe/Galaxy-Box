//! `gxprep census`: checks a dump, then counts what is on it. The report holds numbers and file names only; see
//! `gxprep_core::census`.

use std::fs::{self, File, OpenOptions};
use std::io::{self, IsTerminal, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

use gxprep_core::census::{Census, Checked};
use gxprep_core::disc::{validate, Folder, Found, Input, Key, ReadAt, Target};
use gxprep_core::pack::SceneList;

use crate::Error;

#[derive(Default)]
pub struct Options {
    pub dump: PathBuf,
    pub report: PathBuf,
    pub key: Option<PathBuf>,
    pub scenes: Option<PathBuf>,
    /// Takes any disc. For test discs.
    pub unchecked: bool,
}

pub fn run(options: &Options, out: &mut dyn Write) -> Result<(), Error> {
    let states_to = options.report.with_extension("tev-states.txt");
    // Before the long part, so that nothing is lost to a name that is taken.
    for to in [&options.report, &states_to] {
        if to.exists() {
            let to = to.display();
            return Err(format!("{to} exists already. Remove it or pick another name").into());
        }
    }
    let scenes = match &options.scenes {
        Some(p) => {
            let text = fs::read_to_string(p).map_err(|e| format!("{}: {e}", p.display()))?;
            SceneList::parse(&text)?
        }
        None => SceneList::default(),
    };
    let key = options.key.as_deref().map(read_key).transpose()?;
    let target = if options.unchecked {
        let found = Found::open(open(&options.dump)?)?;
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
    let (mut disc, report) = validate(open(&options.dump)?, key.as_ref(), &target, &mut |p| {
        shown.show("checking", p.done, p.total)
    })
    .map_err(|e| {
        shown.clear();
        format!("this dump did not pass the checks, so there is no census: {e}")
    })?;
    shown.clear();
    let checked = Checked {
        right_disc: !options.unchecked,
        proven: report.proven,
    };
    drop(report);
    let census = Census::take(&mut disc, &scenes, &mut |done, total| {
        shown.show("counting", done, total)
    });
    shown.clear();
    let census = census?;
    write_new(&options.report, &census.report(checked))?;
    write_new(&states_to, &census.states())?;
    writeln!(out, "wrote {}", options.report.display())?;
    writeln!(out, "wrote {}", states_to.display())?;
    writeln!(
        out,
        "{} errors, {} files skipped on purpose; both are listed in the report",
        census.errors(),
        census.skipped()
    )?;
    Ok(())
}

fn write_new(to: &Path, text: &str) -> Result<(), Error> {
    let failed = |e: io::Error| format!("{}: {e}", to.display());
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(to)
        .map_err(failed)?;
    file.write_all(text.as_bytes()).map_err(failed)?;
    Ok(())
}

/// Progress on the terminal, when there is one.
#[derive(Default)]
struct Percent(Option<u64>);

impl Percent {
    fn show(&mut self, what: &str, done: u64, total: u64) {
        let percent = done * 100 / total.max(1);
        if io::stderr().is_terminal() && self.0.replace(percent) != Some(percent) {
            eprint!("\r{what} {percent}% ");
        }
    }

    fn clear(&mut self) {
        if self.0.take().is_some() {
            eprint!("\r             \r");
        }
    }
}

fn read_key(path: &Path) -> Result<Key, Error> {
    let failed = |e: io::Error| format!("{}: {e}", path.display());
    let mut contents = Vec::new();
    let file = File::open(path).map_err(failed)?;
    file.take(4096).read_to_end(&mut contents).map_err(failed)?;
    Ok(Key::from_file(&contents)?)
}

fn open(path: &Path) -> Result<Input, Error> {
    if path.is_dir() {
        return Ok(Input::Folder(Box::new(DiskFolder(path.to_path_buf()))));
    }
    let file = File::open(path).map_err(|e| format!("{}: {e}", path.display()))?;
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

struct DiskFolder(PathBuf);

impl Folder for DiskFolder {
    fn list(&mut self) -> io::Result<Vec<(String, u64)>> {
        let mut files = Vec::new();
        let mut folders = vec![(self.0.clone(), String::new())];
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
        let mut file = File::open(self.0.join(path))?;
        file.seek(SeekFrom::Start(offset))?;
        file.read_exact(buf)
    }
}
