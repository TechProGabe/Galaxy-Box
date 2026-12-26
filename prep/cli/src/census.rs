//! `gxprep census`: checks a dump, then counts what is on it. The report holds numbers and file names only; see
//! `gxprep_core::census`.

use std::fs::{self, OpenOptions};
use std::io::{self, IsTerminal, Write};
use std::path::{Path, PathBuf};

use gxprep_core::census::{Census, Checked};
use gxprep_core::disc::{validate, Found, Target};
use gxprep_core::pack::SceneList;

use crate::dump::{open, read_key};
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
    let loaded_to = options.report.with_extension("loaded.txt");
    let bends_to = options.report.with_extension("bends.txt");
    let textures_to = options.report.with_extension("textures.txt");
    let placed_to = options.report.with_extension("placed.txt");
    let colors_to = options.report.with_extension("colors.txt");
    // Before the long part, so that nothing is lost to a name that is taken.
    for to in [
        &options.report,
        &states_to,
        &loaded_to,
        &bends_to,
        &textures_to,
        &placed_to,
        &colors_to,
    ] {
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
    write_new(&loaded_to, &census.loaded())?;
    write_new(&bends_to, &census.bends())?;
    write_new(&textures_to, &census.textures_list())?;
    write_new(&placed_to, &census.placed())?;
    write_new(&colors_to, &census.colors_list())?;
    writeln!(out, "wrote {}", options.report.display())?;
    writeln!(out, "wrote {}", states_to.display())?;
    writeln!(out, "wrote {}", loaded_to.display())?;
    writeln!(
        out,
        "wrote {}. It has names of materials and textures",
        bends_to.display()
    )?;
    writeln!(out, "wrote {}", textures_to.display())?;
    writeln!(
        out,
        "wrote {}. It has names of zones and objects",
        placed_to.display()
    )?;
    writeln!(
        out,
        "{} errors, {} files skipped on purpose and {} left out of archives; all are listed in the report",
        census.errors(),
        census.skipped(),
        census.unused()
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
