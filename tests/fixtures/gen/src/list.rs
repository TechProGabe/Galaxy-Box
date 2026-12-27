//! Reads the lists in `lists/`, which say what is on a made-up disc. The README has their format.

use std::collections::{BTreeMap, BTreeSet};

use crate::wii::archive::{rarc, tree, yay0, yaz0, Files};
use crate::wii::layout::{motion, Change, Kind, Layout, Pane};
use crate::wii::model::{Material, Model, Tev};
use crate::wii::motion::{animation, sounds, KINDS};
use crate::wii::program::dol;
use crate::wii::texture::{tpl, Picture, FORMATS};
use crate::wii::{camera, collision, font, ghost, message, movie, particle, sound, table};
use gxprep_core::conv::dol::{FOLDER, ITEMS};
use gxprep_core::pack::format::canonical_path;

/// What is on the disc.
pub struct Source {
    pub files: Files,
    pub dol: Vec<u8>,
    /// Lines for a `SceneList`.
    pub scenes: String,
    /// What every file is there for, by its path in the pack.
    pub about: BTreeMap<String, String>,
}

struct Line {
    number: usize,
    indent: usize,
    text: String,
}

/// `a{b,c}d` as `abd` and `acd`. The last braces change fastest.
fn expand(word: &str) -> Vec<String> {
    let parts = word.split_once('{').and_then(|(before, rest)| {
        let (inside, after) = rest.split_once('}')?;
        Some((before, inside, after))
    });
    match parts {
        None => vec![word.into()],
        Some((before, inside, after)) => {
            let ends = expand(after);
            let one = |i: &str| {
                ends.iter()
                    .map(|e| format!("{before}{i}{e}"))
                    .collect::<Vec<_>>()
            };
            inside.split(',').flat_map(one).collect()
        }
    }
}

/// One line for one file or a few of the same type.
struct Item {
    keyword: String,
    names: Vec<String>,
    options: BTreeMap<String, String>,
    /// Lines below it that start with `|` or `>`, without that.
    rows: Vec<String>,
}

impl Item {
    fn parse(text: &str) -> Self {
        let mut words = text.split_whitespace();
        let keyword = words.next().unwrap_or_default().to_string();
        let (mut names, mut options) = (Vec::new(), BTreeMap::new());
        for word in words {
            match word.split_once('=') {
                Some((k, v)) => {
                    options.insert(k.to_string(), v.to_string());
                }
                None => names.extend(expand(word)),
            }
        }
        Item {
            keyword,
            names,
            options,
            rows: Vec::new(),
        }
    }

    /// Takes the option, so that what is left over is a mistake.
    fn take(&mut self, name: &str) -> Option<String> {
        self.options.remove(name)
    }

    fn list(&mut self, name: &str) -> Vec<String> {
        let value = self.take(name).unwrap_or_default();
        // At the commas that aren't inside braces.
        let mut depth = 0;
        let words = value.split(|c| {
            match c {
                '{' => depth += 1,
                '}' => depth -= 1,
                _ => {}
            }
            c == ',' && depth == 0
        });
        words.filter(|w| !w.is_empty()).flat_map(expand).collect()
    }

    fn number(&mut self, name: &str, default: u16) -> Result<u16, String> {
        match self.take(name) {
            None => Ok(default),
            Some(v) => v.parse().map_err(|_| format!("bad {name} {v}")),
        }
    }

    fn flag(&mut self, name: &str) -> bool {
        let at = self.names.iter().position(|n| n == name);
        at.map(|i| self.names.remove(i)).is_some()
    }
}

/// The file name without folders and extension.
fn stem(path: &str) -> &str {
    let name = path.rsplit('/').next().unwrap_or(path);
    name.split_once('.').map_or(name, |n| n.0)
}

/// Whether an animation starts over at its end. Nothing that game code waits for may, or it waits forever.
fn is_loop(name: &str) -> bool {
    ["Wait", "Loop"].iter().any(|w| name.contains(w)) && !name.ends_with("Start")
}

/// One archive, or the files directly on the disc.
#[derive(Default)]
struct Folder {
    files: Files,
    about: Vec<(String, String)>,
    /// Of the last model, for the animations after it.
    joints: Vec<String>,
    materials: Vec<String>,
    /// Of the last layout.
    panes: Vec<String>,
}

impl Folder {
    fn add(&mut self, path: impl Into<String>, data: Vec<u8>, about: impl Into<String>) {
        let path = path.into();
        self.about.push((path.clone(), about.into()));
        self.files.push((path, data));
    }

    fn item(&mut self, mut item: Item) -> Result<(), String> {
        let i = &mut item;
        match i.keyword.clone().as_str() {
            "model" => self.model(i)?,
            "layout" => self.layout(i)?,
            "move" => self.moves(i)?,
            "table" | "path" | "camera" => self.table(i)?,
            "messages" => self.messages(i)?,
            "effects" => self.effects(i)?,
            "collision" => {
                let size = f32::from(i.number("size", 1000)?);
                let height = f32::from(i.number("height", 0)?);
                for n in &i.names {
                    let about = format!("floor of two triangles, {size} units to each side");
                    self.add(format!("{n}.kcl"), collision::floor(size, height), about);
                }
            }
            "texture" => self.textures(i)?,
            "font" if i.flag("controls") => {
                for n in &i.names {
                    self.add(format!("{n}.brfnt"), font::controls(), "font of pictures");
                }
            }
            "font" => {
                let ways = i.flag("ways");
                let ranges = match i.take("letters").as_deref() {
                    Some("few") => vec![(0x20, 0x20), (0x30, 0x39), (0x41, 0x5A)],
                    _ if ways => vec![(0x20, 0x7E), (0xC0, 0xFF), (0x3042, 0x3052)],
                    _ => vec![(0x20, 0x7E), (0xA1, 0xFF)],
                };
                for n in &i.names {
                    let about = format!("font, {} ranges of characters", ranges.len());
                    self.add(format!("{n}.brfnt"), font::font(&ranges, ways), about);
                }
            }
            "shot" => {
                let keys = i.flag("keys");
                let frames = u32::from(i.number("frames", 30)?);
                for n in &i.names {
                    let how = if keys {
                        "keys"
                    } else {
                        "a value for every frame"
                    };
                    self.add(
                        format!("{n}.canm"),
                        camera::path(keys, frames),
                        format!("camera animation with {how}"),
                    );
                }
            }
            "ghost" => {
                let frames = u32::from(i.number("frames", 30)?);
                for n in &i.names {
                    let about = format!("race of {frames} frames for the ghost");
                    self.add(format!("{n}.gst"), ghost::race(frames), about);
                }
            }
            "settings" => {
                for n in &i.names {
                    let text = b"\t4\tmLayerNum\r\n\t2\tmGradTexMode\r\n";
                    self.add(n, text.to_vec(), "settings as text");
                }
            }
            "leftover" => {
                for n in &i.names {
                    self.add(n, b"1".to_vec(), "a tool's file that no code asks for");
                }
            }
            "movie" => {
                let sound = i.flag("sound");
                let frames = u32::from(i.number("frames", 3)?);
                // KB in all: for a test that puts a real one there.
                let room = usize::from(i.number("room", 0)?) * 1024;
                for n in &i.names {
                    let mut data = movie::movie(frames, sound);
                    data.resize(data.len().max(room), 0);
                    let with = if sound { "with" } else { "without" };
                    self.add(
                        format!("{n}.thp"),
                        data,
                        format!("{frames} empty frames {with} sound"),
                    );
                }
            }
            "sounds" => {
                for n in &i.names {
                    self.add(
                        format!("{n}.bas"),
                        sounds(&[(1, 0.0), (2, 12.5)]),
                        "two sounds along an animation",
                    );
                }
            }
            "soundarchive" => {
                let stream = i.take("stream").ok_or("no stream=")?;
                for n in &i.names {
                    let (archive, files) = sound::archive(&stream);
                    let about = "sound archive: 2 wave files, 2 banks, 4 sounds, in Yaz0";
                    self.add(format!("{n}/SMR.szs"), yaz0(&archive), about);
                    for (file, data) in files {
                        let about = "samples of the sound archive's waves";
                        self.add(format!("{n}/Waves/{file}"), data, about);
                    }
                }
            }
            "stream" => {
                for n in &i.names {
                    let about = "stream of two channels with a loop";
                    self.add(format!("{n}.ast"), sound::made_stream(), about);
                }
            }
            "sequence" => {
                let looped = i.flag("loop");
                let packed = i.flag("packed");
                for n in &i.names {
                    let how = if looped { "over and over" } else { "once" };
                    let about = format!("sequence of four notes and drums, {how}");
                    let data = sound::sequence(looped);
                    match packed {
                        true => self.add(format!("{n}.szs"), yaz0(&data), about + ", in Yaz0"),
                        false => self.add(format!("{n}.bms"), data, about),
                    }
                }
            }
            "phrases" => {
                for n in &i.names {
                    self.add(format!("{n}.bme"), sound::phrases(), "two melody phrases");
                    self.add(format!("{n}.bmt"), sound::phrase_names(), "their names");
                }
            }
            "chords" => {
                for n in &i.names {
                    let about = "two chords and a scale";
                    self.add(format!("{n}.cit"), sound::chords(), about);
                }
            }
            "remixes" => {
                for n in &i.names {
                    let about = "a melody of three notes to collect";
                    self.add(format!("{n}.brs"), sound::remixes(), about);
                }
            }
            "speaker" => {
                for n in &i.names {
                    self.add(
                        format!("{n}.bct"),
                        sound::speaker_table(),
                        "two Remote sounds",
                    );
                    self.add(format!("{n}.csw"), sound::speaker_waves(), "their samples");
                }
            }
            "folder" => {
                for n in &i.names {
                    self.files.push((format!("{n}/"), Vec::new()));
                }
            }
            kind if KINDS.contains(&kind) => self.animations(kind, i)?,
            other => return Err(format!("unknown keyword {other}")),
        }
        match item.options.keys().next() {
            Some(o) => Err(format!("unknown option {o}")),
            None => Ok(()),
        }
    }

    fn model(&mut self, i: &mut Item) -> Result<(), String> {
        let kind = i.take("kind").unwrap_or("bdl4".into());
        let (skinned, inside) = (i.flag("skinned"), i.flag("inside"));
        let texture = i.take("texture").unwrap_or("cmpr".into());
        let bends = i.take("bends");
        let size = f32::from(i.number("size", 50)?);
        let (joints, materials) = (i.list("joints"), i.list("materials"));
        let mut tev = Vec::new();
        for name in i.list("tev") {
            tev.push(Tev::named(&name).ok_or(format!("bad tev {name}"))?);
        }
        for name in &i.names {
            let or = |list: &[String], default: String| match list {
                [] => vec![default],
                l => l.to_vec(),
            };
            let mut parsed: Vec<(String, usize)> = Vec::new();
            for j in or(&joints, stem(name).into()) {
                // Under the first joint unless it says where.
                let (joint, parent) = j.split_once(':').unwrap_or((&j, ""));
                let place = parsed.iter().position(|(n, _)| n == parent);
                if place.is_none() && !parent.is_empty() {
                    return Err(format!("no joint {parent} before {joint}"));
                }
                parsed.push((joint.into(), place.unwrap_or(0)));
            }
            self.joints = parsed.iter().map(|j| j.0.clone()).collect();
            self.materials = or(&materials, format!("{}_v", stem(name)));
            let textured = texture != "none";
            let one = |(n, name): (usize, &String)| Material {
                name: name.clone(),
                texture: textured.then_some(n as u16),
                tev: tev.get(n).copied().unwrap_or(Tev::Plain),
            };
            // A material called `Normal` has a texture called so too, which has to keep its exact texels.
            let pictures = self.materials.iter().filter(|_| textured);
            let mut textures: Vec<_> = pictures
                .map(|m| (format!("{m}_tex"), Picture::new(m, &texture, 16, 16)))
                .collect();
            let number = textures.len() as u16;
            // The same in every model that says this name.
            textures.extend(bends.iter().map(|name| {
                let picture = Picture::new(name, "cmpr", 128, 128);
                (format!("{name}_ind"), picture)
            }));
            let model = Model {
                joints: parsed,
                materials: self.materials.iter().enumerate().map(one).collect(),
                textures,
                bends: bends.as_ref().map(|_| number),
                skinned,
                size,
                inside,
                kind: kind.clone(),
            };
            let about = format!(
                "{kind} model, {} joints, {} materials, {} textures{}",
                model.joints.len(),
                model.materials.len(),
                model.textures.len(),
                if skinned { ", skinned" } else { "" }
            );
            self.add(format!("{name}.{}", &kind[..3]), model.write(), about);
        }
        Ok(())
    }

    fn animations(&mut self, kind: &str, i: &mut Item) -> Result<(), String> {
        let frames = i.number("frames", 30)?;
        let by_joint = ["bck", "bca", "bva"].contains(&kind);
        let mut targets = i.list("for");
        if targets.is_empty() {
            targets = if by_joint {
                &self.joints
            } else {
                &self.materials
            }
            .clone();
        }
        if targets.is_empty() {
            return Err("no model before it and no for=".into());
        }
        for name in &i.names {
            let looped = is_loop(name);
            let data = animation(kind, frames, looped, &targets);
            let how = if looped { "over and over" } else { "once" };
            self.add(
                format!("{name}.{kind}"),
                data,
                format!("{kind} animation, {frames} frames, {how}"),
            );
        }
        Ok(())
    }

    fn textures(&mut self, i: &mut Item) -> Result<(), String> {
        let formats = match i.take("format").as_deref() {
            None => vec!["rgb5a3".to_string()],
            Some("all") => FORMATS.map(|f| f.0.to_string()).to_vec(),
            Some(f) => f.split(',').map(String::from).collect(),
        };
        let (width, height) = (i.number("width", 32)?, i.number("height", 32)?);
        let levels = i.number("levels", 1)? as u8;
        let together = i.flag("tpl");
        let shaded = i.flag("shaded");
        for name in &i.names {
            let make = |f: &String| {
                let mut picture = Picture::new(name, f, width, height).with_levels(levels);
                picture.shaded = shaded;
                picture
            };
            let about = |f: &str| format!("{f} texture, {width}x{height}, {levels} levels");
            if together {
                let all: Vec<Picture> = formats.iter().map(make).collect();
                self.add(format!("{name}.tpl"), tpl(&all), about(&formats.join(" ")));
                continue;
            }
            for f in &formats {
                let suffix = if formats.len() > 1 {
                    format!("_{f}")
                } else {
                    String::new()
                };
                self.add(format!("{name}{suffix}.bti"), make(f).bti(), about(f));
            }
        }
        Ok(())
    }

    fn layout(&mut self, i: &mut Item) -> Result<(), String> {
        let middle = i.flag("middle");
        let mut panes: Vec<Pane> = Vec::new();
        for (option, kind) in [
            ("panes", Kind::Plain),
            ("bounds", Kind::Bounds),
            ("buttons", Kind::Plain),
            ("pictures", Kind::Picture),
            ("windows", Kind::Window),
            ("texts", Kind::Text),
        ] {
            if option == "buttons" {
                // The game asks for a button's outside first and for where to point at second.
                for b in i.list("buttons") {
                    let (outside, inside) = b
                        .split_once(':')
                        .ok_or(format!("{b}: not outside:inside"))?;
                    let at = panes.iter().position(|p| p.name == outside);
                    let at = at.unwrap_or_else(|| {
                        panes.push(Pane {
                            name: outside.into(),
                            kind: Kind::Plain,
                            user: String::new(),
                            parent: None,
                        });
                        panes.len() - 1
                    });
                    if inside != outside && !panes.iter().any(|p| p.name == inside) {
                        panes.push(Pane {
                            name: inside.into(),
                            kind: Kind::Picture,
                            user: String::new(),
                            parent: Some(at),
                        });
                    }
                }
                continue;
            }
            for p in i.list(option) {
                let (place, user) = p.split_once(':').unwrap_or((&p, ""));
                let (parent, name) = match place.rsplit_once('/') {
                    None => (None, place),
                    Some((parent, name)) => {
                        let at = panes.iter().position(|p| p.name == parent);
                        (
                            Some(at.ok_or(format!("no pane {parent} before {name}"))?),
                            name,
                        )
                    }
                };
                if name.len() > 16 || panes.iter().any(|p| p.name == name) {
                    return Err(format!("pane {name} is there already or too long"));
                }
                panes.push(Pane {
                    name: name.into(),
                    kind: kind.clone(),
                    user: user.into(),
                    parent,
                });
            }
        }
        let mut groups = Vec::new();
        for g in i.list("groups") {
            let (name, members) = g
                .split_once(':')
                .ok_or(format!("{g}: not name:pane+pane"))?;
            groups.push((
                name.to_string(),
                members.split('+').map(String::from).collect(),
            ));
        }
        let fonts = match i.take("font") {
            Some(f) => vec![format!("{f}.brfnt")],
            None => vec!["MessageFont26.brfnt".into()],
        };
        let [name] = &i.names[..] else {
            return Err("one layout a line".into());
        };
        self.panes = panes.iter().map(|p| p.name.clone()).collect();
        let pictures = panes
            .iter()
            .any(|p| matches!(p.kind, Kind::Picture | Kind::Window));
        let about = format!("layout of {} panes, {} groups", panes.len(), groups.len());
        let layout = Layout {
            panes,
            texture: format!("{name}.tpl"),
            fonts,
            groups,
            middle,
        };
        self.add(format!("blyt/{name}.brlyt"), layout.write(), about);
        if pictures {
            let picture = Picture::new(name, "rgb5a3", 32, 32);
            self.add(
                format!("timg/{name}.tpl"),
                tpl(&[picture]),
                "the layout's texture",
            );
        }
        Ok(())
    }

    /// Animations of the last layout.
    fn moves(&mut self, i: &mut Item) -> Result<(), String> {
        let frames = i.number("frames", 30)?;
        let everything = i.flag("everything");
        let mut panes = i.list("panes");
        if panes.is_empty() {
            // The root, and with it all others.
            panes = vec!["RootPane".into()];
        }
        if let Some(p) = panes
            .iter()
            .find(|p| *p != "RootPane" && !self.panes.contains(p))
        {
            return Err(format!("the layout has no pane {p}"));
        }
        for name in &i.names {
            let change = match name.as_str() {
                _ if everything => Change::Everything,
                n if n.contains("Appear") => Change::In,
                n if n.contains("End") || n.contains("Hide") => Change::Out,
                _ => Change::Pulse,
            };
            let textures = if everything {
                vec![format!("{name}.tpl")]
            } else {
                vec![]
            };
            let looped = is_loop(name);
            let data = motion(change, frames, looped, &panes, &textures);
            let how = if looped { "over and over" } else { "once" };
            self.add(
                format!("anim/{name}.brlan"),
                data,
                format!("layout animation, {frames} frames, {how}"),
            );
        }
        Ok(())
    }

    fn table(&mut self, i: &mut Item) -> Result<(), String> {
        let mut names = i.names.iter();
        let name = names.next().ok_or("no name")?;
        let columns: Vec<String> = names.cloned().collect();
        let mut rows = Vec::new();
        for row in i.rows.iter().flat_map(|r| expand(r)) {
            let mut cells: Vec<String> = row.split_whitespace().map(String::from).collect();
            if cells.last().is_some_and(|c| c == "..") {
                cells.pop();
                let last = cells.last().cloned().ok_or("nothing to repeat")?;
                cells.resize(columns.len(), last);
            }
            rows.push(cells);
        }
        let about = format!("table of {} columns, {} rows", columns.len(), rows.len());
        self.add(name.clone(), table::table(&columns, &rows)?, about);
        Ok(())
    }

    fn messages(&mut self, i: &mut Item) -> Result<(), String> {
        let flow = i.flag("flow");
        let talks: Vec<String> = i
            .take("talks")
            .iter()
            .flat_map(|t| t.split('/'))
            .map(String::from)
            .collect();
        let mut sorted = BTreeMap::new();
        for row in &i.rows {
            let (id, text) = row.split_once(' ').unwrap_or((row, ""));
            for id in expand(id) {
                // No text: the name, so that it can be seen on a screen which one it is.
                let text = if text.is_empty() { &id } else { text }.trim().to_string();
                if sorted.insert(id.clone(), text).is_some() {
                    return Err(format!("message {id} is there twice"));
                }
            }
        }
        let texts: Vec<&String> = sorted.values().collect();
        let number = |id: &str| {
            let (id, asks) = id.strip_suffix('?').map_or((id, false), |id| (id, true));
            let at = sorted.keys().position(|k| k == id);
            Ok((
                at.ok_or(format!("no message {id} to talk about"))? as u16,
                asks,
            ))
        };
        let talks = talks
            .iter()
            .map(|t| t.split(',').map(number).collect::<Result<Vec<_>, String>>())
            .collect::<Result<Vec<_>, String>>()?;
        // The game looks through the names by halves.
        let ids: Vec<Vec<String>> = sorted
            .keys()
            .enumerate()
            .map(|(n, id)| vec![id.clone(), n.to_string()])
            .collect();
        let about = format!(
            "{} messages{}",
            texts.len(),
            if flow || !talks.is_empty() {
                " and a conversation"
            } else {
                ""
            }
        );
        self.add(
            "Message.bmg",
            message::messages(&texts, flow, &talks),
            about,
        );
        let columns = ["MessageId:s".to_string(), "Index:i".to_string()];
        self.add(
            "MessageId.tbl",
            table::table(&columns, &ids)?,
            "message numbers by name",
        );
        Ok(())
    }

    fn effects(&mut self, i: &mut Item) -> Result<(), String> {
        let blocks = usize::from(i.flag("blocks"));
        let names: BTreeSet<&String> = i.names.iter().collect();
        let extras: Vec<(usize, bool)> = names
            .iter()
            .enumerate()
            .map(|(n, name)| (blocks * n.min(7), name.contains("Loop")))
            .collect();
        let picture = Picture::new("effect", "ia8", 16, 16);
        let about = format!("{} effects, one texture", names.len());
        self.add(
            "Particles.jpc",
            particle::effects(&extras, &[("effect", picture)]),
            about,
        );
        let rows: Vec<Vec<String>> = names.iter().map(|n| vec![n.to_string()]).collect();
        self.add(
            "ParticleNames.bcsv",
            table::table(&["name:s".into()], &rows)?,
            "effect names in order",
        );
        Ok(())
    }

    fn put_archive(&mut self, path: &str, inside: Folder, packing: &str) -> Result<(), String> {
        for (name, about) in inside.about {
            self.about.push((format!("{path}/{name}"), about));
        }
        let data = rarc(stem(path), &tree(inside.files));
        let (data, about) = match packing {
            "yaz0" => (yaz0(&data), "archive in Yaz0"),
            "yay0" => (yay0(&data), "archive in Yay0"),
            "none" => (data, "archive, not compressed"),
            _ => return Err(format!("unknown packing {packing}")),
        };
        self.add(path, data, about);
        Ok(())
    }
}

/// Fills `folder` from the lines at the start of `lines` that are indented deeper than `above`.
fn fill(folder: &mut Folder, lines: &[Line], above: usize, name: &str) -> Result<(), String> {
    let mut at = 0;
    while let Some(line) = lines.get(at).filter(|l| l.indent > above) {
        let failed = |e: String| format!("line {}: {e}", line.number);
        let text = line.text.replace('$', name);
        let below = lines[at + 1..]
            .iter()
            .take_while(|l| l.indent > line.indent)
            .count();
        let inside = &lines[at + 1..at + 1 + below];
        let mut item = Item::parse(&text);
        if item.keyword == "archive" {
            let packing = item.take("packing").unwrap_or("none".into());
            for path in &item.names {
                let mut inner = Folder::default();
                fill(&mut inner, inside, line.indent, stem(path))?;
                folder.put_archive(path, inner, &packing).map_err(failed)?;
            }
        } else {
            for l in inside {
                let row = l.text.strip_prefix(['|', '>']);
                let row = row.ok_or(format!("line {}: not a row", l.number))?;
                item.rows.push(row.replace('$', name).trim().to_string());
            }
            folder.item(item).map_err(failed)?;
        }
        at += 1 + below;
    }
    Ok(())
}

pub fn read(text: &str) -> Result<Source, String> {
    let mut lines = Vec::new();
    let mut words: Vec<(String, String)> = Vec::new();
    for (i, l) in text.lines().enumerate() {
        let text = l.trim();
        if text.is_empty() || text.starts_with('#') {
            continue;
        }
        let text = words
            .iter()
            .fold(text.to_string(), |t, (k, v)| t.replace(k, v));
        // A name for a list that is used more than once.
        if let Some((name, value)) = text.strip_prefix("let ").and_then(|t| t.split_once(' ')) {
            words.push((format!("@{name}"), value.trim().into()));
            continue;
        }
        lines.push(Line {
            number: i + 1,
            indent: l.len() - l.trim_start().len(),
            text,
        });
    }
    let mut disc = Folder::default();
    let mut program = Folder::default();
    let mut scenes = String::new();
    let mut scene = "0";
    let mut at = 0;
    while let Some(line) = lines.get(at) {
        if line.indent != 0 {
            return Err(format!("line {}: belongs to nothing", line.number));
        }
        let below = lines[at + 1..].iter().take_while(|l| l.indent > 0).count();
        let inside = &lines[at + 1..at + 1 + below];
        at += 1 + below;
        let failed = |e: String| format!("line {}: {e}", line.number);
        let before = disc.files.len();
        let mut head = Item::parse(&line.text);
        match head.keyword.as_str() {
            "scene" => scene = line.text["scene".len()..].trim(),
            "disc" => fill(&mut disc, inside, 0, "")?,
            "program" => fill(&mut program, inside, 0, "")?,
            // Archives on the disc: a folder and names without extension, all with the same contents.
            "archives" => {
                let packing = head.take("packing").unwrap_or("yaz0".into());
                // The same in other folders, as each language has them.
                let also = head.list("also");
                let (path, names) = head
                    .names
                    .split_first()
                    .ok_or("no folder")
                    .map_err(|e| failed(e.into()))?;
                for name in names {
                    for path in std::iter::once(path).chain(&also) {
                        let mut inner = Folder::default();
                        fill(&mut inner, inside, 0, stem(name))?;
                        disc.put_archive(&format!("{path}/{name}.arc"), inner, &packing)
                            .map_err(failed)?;
                    }
                }
            }
            other => return Err(failed(format!("unknown keyword {other}"))),
        }
        for (path, _) in &disc.files[before..] {
            scenes += &format!("{scene} {path}\n");
        }
    }

    let mut about = BTreeMap::new();
    for (path, text) in disc.about {
        let path = canonical_path(&path).ok_or(format!("{path}: not a path for a pack"))?;
        if about.insert(path.clone(), text).is_some() {
            return Err(format!("{path} is there twice"));
        }
    }
    for (path, text) in program.about {
        about.insert(format!("{FOLDER}/{}", path.to_lowercase()), text);
    }
    let mut items: [Vec<u8>; 3] = Default::default();
    for (item, file) in items.iter_mut().zip(&ITEMS) {
        let found = program
            .files
            .iter()
            .find(|f| f.0.eq_ignore_ascii_case(file.file));
        *item = found
            .ok_or(format!("the program has no {}", file.file))?
            .1
            .clone();
    }
    Ok(Source {
        files: disc.files,
        dol: dol(&items),
        scenes,
        about,
    })
}
