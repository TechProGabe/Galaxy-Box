//! Makes a pack without any game data: a list of invented files, a disc image with them, and then the same readers and
//! converters that a player's disc goes through. `README.md` says how to use it and how to add to it.

pub mod list;
pub mod wii;

use std::cell::RefCell;
use std::collections::{BTreeMap, BTreeSet};
use std::sync::Mutex;

use gxprep_core::conv::{
    self, dol, skip, Companions, ConvertError, Converter, Emit, CONVERTERS, LEFT_OUT,
};
use gxprep_core::disc::{self, validate, Target};
use gxprep_core::pack::format::{canonical_path, Kind};
use gxprep_core::pack::sha1::hex;
use gxprep_core::pack::{FileMeta, PackWriter, PartSink, SceneList, Summary, WriterOptions};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Size {
    /// One of everything the converters know. Small enough for CI.
    Tiny,
    /// What the game loads up to its title screen, without any sound.
    Stage,
    /// `Stage`, and a dome of the observatory with the galaxies in it, for a player who has the first grand star. Not in `Stage`,
    /// because with that star the game asks other questions when a galaxy is left.
    Dome,
    /// `Stage`, with the sound files of `Tiny`.
    Loud,
    /// `Loud`, but the planet has a material for each way in which GX's colors don't fit in 0 to 255.
    Colors,
}

/// The planet's model in lists/planet.txt, and what it is for `Size::Colors`.
const PLANET: [&str; 2] = [
    "  model $ size=4000 bends=wave\n",
    "  model $ size=4000 bends=wave materials=Plain_v,Above_v,Below_v,Added_v,Beyond_v,Stage_v,Between_v,Past_v tev=plain,above,below,added,beyond,stage,between,past\n",
];

/// What `Size::Dome` has in place of lines of `Size::Stage`.
const DOME: [[&str; 2]; 6] = [
    // One star is enough for a galaxy, and the first grand star is in the last of them
    [
        "    | EggStarGalaxy 7 1 Galaxy1\n",
        "    | EggStarGalaxy 1 1 Galaxy1\n    | OceanFloaterLandGalaxy 1 1 Galaxy3\n    | HeavensDoorGalaxy 0 1 Galaxy4\n",
    ],
    ["    | HeavensDoorGalaxy 3 0 -\n", ""],
    [
        "    | 1 Test 0 - - 0 0 0\n  table ZoneList.bcsv ZoneName:s\n    | AstroGalaxy\n",
        "    | {1,2,3,4,5} Test 0 - - 0 0 0\n  table ZoneList.bcsv ZoneName:s\n    | AstroGalaxy\n",
    ],
    // Where Mario stands after the way out of the dome
    [
        "  table jmp/Placement/Common/ObjInfo @object\n    | AstroBaseC ",
        "    | Mario 1 0 0 200 0 0 0 0 1 1 1\n  table jmp/Placement/Common/ObjInfo @object\n    | AstroBaseC ",
    ],
    // Shows the map, which is drawn once while the observatory loads. Its list of stars needs a galaxy that is open
    [
        "    | VROrbit 30 ",
        "    | ButlerMap 32 -1 -1 -1 -1 -1 -1 -1 -1 2000 3000 -7000 0 0 0 1 1 1 -1 ..\n    | VROrbit 30 ",
    ],
    // The way in, for whoever has the first grand star
    [
        " 0 3000 -7000 0 0 0 1 1 1 -1 ..\n  table jmp/Placement/Common/AreaObjInfo @object\n",
        " 0 3000 -7000 0 0 0 1 1 1 -1 ..\n  table jmp/Placement/Common/AreaObjInfo @object\n    | AstroChangeStageCube 31 5 1 1 -1 -1 -1 -1 -1 1500 -50 1500 0 0 0 0.4 0.4 0.4 -1 ..\n",
    ],
];

impl Size {
    pub const ALL: [Size; 5] = [
        Size::Tiny,
        Size::Stage,
        Size::Dome,
        Size::Loud,
        Size::Colors,
    ];

    pub fn name(self) -> &'static str {
        match self {
            Size::Tiny => "tiny",
            Size::Stage => "stage",
            Size::Dome => "dome",
            Size::Loud => "loud",
            Size::Colors => "colors",
        }
    }

    pub fn list(self) -> String {
        let text = match self {
            Size::Tiny => concat!(
                include_str!("../lists/tiny.txt"),
                include_str!("../lists/sound.txt")
            ),
            Size::Stage => concat!(
                include_str!("../lists/stage.txt"),
                include_str!("../lists/planet.txt"),
                include_str!("../lists/scenes.txt"),
                include_str!("../lists/observatory.txt")
            ),
            Size::Dome => concat!(
                include_str!("../lists/stage.txt"),
                include_str!("../lists/planet.txt"),
                include_str!("../lists/scenes.txt"),
                include_str!("../lists/observatory.txt"),
                include_str!("../lists/dome.txt")
            ),
            Size::Loud | Size::Colors => concat!(
                include_str!("../lists/stage.txt"),
                include_str!("../lists/planet.txt"),
                include_str!("../lists/scenes.txt"),
                include_str!("../lists/observatory.txt"),
                include_str!("../lists/sound.txt")
            ),
        };
        let changes: &[[&str; 2]] = match self {
            Size::Dome => &DOME,
            Size::Colors => &[PLANET],
            _ => &[],
        };
        changes.iter().fold(text.into(), |text, [from, to]| {
            assert_eq!(text.matches(from).count(), 1, "{from}");
            text.replace(from, to)
        })
    }
}

/// One file of the pack.
#[derive(Clone, Debug)]
pub struct Entry {
    pub path: String,
    pub scene: u32,
    pub kind: Kind,
    pub bytes: usize,
    /// Which converter made it.
    pub converter: &'static str,
    pub about: String,
}

pub struct Made {
    pub summary: Summary,
    pub entries: Vec<Entry>,
    /// Every converter that had a file to convert, by name.
    pub converters: BTreeSet<&'static str>,
    /// Files left out on purpose, those inside archives too: path and why.
    pub skipped: Vec<(String, &'static str)>,
}

impl Made {
    /// A line for each file, in the order they lie in the pack.
    pub fn manifest(&self, size: Size) -> String {
        let mut out = format!(
            "# Galaxy-Box test pack '{}', made by tests/fixtures/gen. No game data.\n# root {}\n# scene\tkind\tbytes\tconverter\tpath\twhat it is\n",
            size.name(),
            hex(&self.summary.root)
        );
        for (path, why) in &self.skipped {
            out += &format!("# left out on purpose: {path}: {why}\n");
        }
        for e in &self.entries {
            let kind = e.kind.name().unwrap_or("?");
            out += &format!(
                "{}\t{kind}\t{}\t{}\t{}\t{}\n",
                e.scene, e.bytes, e.converter, e.path, e.about
            );
        }
        out
    }
}

/// The made-up program can't have the hash of the real one, so only that check is left out here.
struct MadeUpProgram;

impl Converter for MadeUpProgram {
    fn name(&self) -> &'static str {
        dol::Program.name()
    }
    fn matches(&self, input: &conv::Input) -> bool {
        dol::Program.matches(input)
    }
    fn convert(&self, input: &conv::Input, emit: &mut Emit) -> Result<(), ConvertError> {
        dol::extract(input, &dol::ITEMS, emit)
    }
}

/// Passes everything on and notes which converter got which file.
struct Witness<'a> {
    inner: &'a dyn Converter,
    seen: &'a Mutex<BTreeMap<String, &'static str>>,
}

impl Converter for Witness<'_> {
    fn name(&self) -> &'static str {
        self.inner.name()
    }
    fn matches(&self, input: &conv::Input) -> bool {
        self.inner.matches(input)
    }
    fn by_signature(&self) -> bool {
        self.inner.by_signature()
    }
    fn needs(&self) -> Option<conv::Needed> {
        self.inner.needs()
    }
    fn stays_packed(&self) -> bool {
        self.inner.stays_packed()
    }

    fn convert(&self, input: &conv::Input, emit: &mut Emit) -> Result<(), ConvertError> {
        self.inner.convert(input, emit)?;
        // What is compressed keeps its path, and what is inside was noted before: that one made the file.
        let mut seen = self.seen.lock().expect("nothing panics while it is locked");
        seen.entry(input.path.into()).or_insert(self.name());
        seen.insert(format!("converter {}", self.name()), self.name());
        Ok(())
    }
}

/// The disc image alone.
pub fn disc_image(size: Size) -> Result<Vec<u8>, String> {
    let source = list::read(&size.list()).map_err(|e| format!("lists/{}.txt, {e}", size.name()))?;
    Ok(wii::disc::rvz(&source.files, &source.dol))
}

/// Writes the pack to `sink`.
pub fn make<S: PartSink>(size: Size, sink: S) -> Result<(Made, S), String> {
    let source = list::read(&size.list()).map_err(|e| format!("lists/{}.txt, {e}", size.name()))?;
    let image = wii::disc::rvz(&source.files, &source.dol);
    pack(&source, image, sink)
}

fn pack<S: PartSink>(source: &list::Source, image: Vec<u8>, sink: S) -> Result<(Made, S), String> {
    let text = |e: &dyn std::fmt::Display| e.to_string();
    let target = Target {
        disc_id: "RMGE01".into(),
        main_dol: None,
        image: None,
        manifest: None,
    };
    let input = disc::Input::Image(Box::new(image));
    let (mut disc, _) = validate(input, None, &target, &mut |_| {}).map_err(|e| text(&e))?;

    let program: &dyn Converter = &MadeUpProgram;
    let seen = Mutex::new(BTreeMap::new());
    let known = CONVERTERS.iter().map(|c| match c.name() {
        n if n == program.name() => program,
        _ => *c,
    });
    let witnesses: Vec<Witness> = known.map(|inner| Witness { inner, seen: &seen }).collect();
    let converters: Vec<&dyn Converter> = witnesses.iter().map(|w| w as &dyn Converter).collect();

    let mut writer = PackWriter::new(sink, &WriterOptions::default()).map_err(|e| text(&e))?;
    let entries = RefCell::new(Vec::new());
    let skipped = RefCell::new(Vec::new());
    let mut convert = |path: &str, data: &[u8], companion: Option<&[u8]>, scene: u32| {
        let input = conv::Input::new(path, data).with(companion);
        conv::convert_with(&converters, &input, &mut |o| {
            if o.kind == LEFT_OUT {
                let why = skip::find_unused(&o.path).map_or("", |s| s.reason);
                skipped.borrow_mut().push((o.path, why));
                return Ok(());
            }
            let meta = FileMeta {
                path: &o.path,
                scene,
                kind: o.kind,
                flags: o.flags,
            };
            let added = writer.add(&meta, &mut o.data.as_slice());
            added.map_err(|e| ConvertError::Output(e.to_string()))?;
            entries.borrow_mut().push(Entry {
                path: o.path,
                scene,
                kind: o.kind,
                bytes: o.data.len(),
                converter: "",
                about: String::new(),
            });
            Ok(())
        })
        .map_err(|e| e.to_string())
    };
    // Boot needs it before anything on the disc.
    convert("main.dol", &disc.main_dol().map_err(|e| text(&e))?, None, 0)?;
    let mut companions = Companions::default();
    let files = disc.files().to_vec();
    let paths: Option<Vec<String>> = files.iter().map(|f| canonical_path(&f.path)).collect();
    let paths = paths.ok_or("a path that can't be stored in a pack")?;
    let scenes = SceneList::parse(&source.scenes).map_err(|e| text(&e))?;
    for (scene, i) in scenes.plan(&paths).map_err(|e| text(&e))? {
        if let Some(s) = skip::find(&paths[i]) {
            let line = (paths[i].clone(), s.reason);
            skipped.borrow_mut().push(line);
            continue;
        }
        let mut data = vec![0; files[i].size as usize];
        disc.read_file(i, 0, &mut data).map_err(|e| text(&e))?;
        let companion = companions.of(&paths[i], &mut |path| {
            let Some(i) = paths.iter().position(|p| p == path) else {
                return Ok(None);
            };
            let mut data = vec![0; files[i].size as usize];
            let read = disc.read_file(i, 0, &mut data);
            read.map(|_| Some(data)).map_err(|e| text(&e))
        });
        let companion = companion.map_err(|e| text(&e))?;
        convert(&paths[i], &data, companion.as_deref(), scene)?;
    }
    let (summary, sink) = writer.finish().map_err(|e| text(&e))?;

    let seen = seen.into_inner().map_err(|e| text(&e))?;
    let mut entries = entries.into_inner();
    for e in &mut entries {
        // A file's side files have its path and more.
        let mut path = e.path.as_str();
        while !seen.contains_key(path) || !source.about.contains_key(path) {
            path = path
                .rsplit_once('/')
                .ok_or(format!("{}: from nowhere", e.path))?
                .0;
        }
        e.converter = seen[path];
        let part = if path == e.path { "" } else { "for the GPU: " };
        e.about = format!("{part}{}", source.about[path]);
    }
    let converters = seen
        .iter()
        .filter(|(k, _)| k.starts_with("converter "))
        .map(|(_, v)| *v)
        .collect();
    let made = Made {
        summary,
        entries,
        converters,
        skipped: skipped.into_inner(),
    };
    Ok((made, sink))
}
