//! What each stage places: the names of objects, by zone and layer, and which layers a scenario shows. With the game's own tables that
//! gives the archives that a stage loads, and with `<report>.loaded.txt` their bytes.
//!
//! Reads the tables as they are on the disc. It has names out of the files, and two numbers of an object: the one that picks a model of a
//! row (`ShapeModelNo`), and for the observatory's domes the one that says which dome. Nothing else, no places and no texts.

use std::collections::BTreeMap;
use std::fmt::Write;

use super::bend::{be16, be32};

/// `StageDataHolder::cLayerDirName`.
const LAYERS: [&str; 17] = [
    "common", "layera", "layerb", "layerc", "layerd", "layere", "layerf", "layerg", "layerh",
    "layeri", "layerj", "layerk", "layerl", "layerm", "layern", "layero", "layerp",
];
/// `AstroMapObjFunction::getModelName` picks the model of these by `Obj_arg0`.
const BY_DOME: [&str; 4] = [
    "AstroDome",
    "AstroDomeSky",
    "AstroDomeEntrance",
    "AstroStarPlate",
];

/// Zone in small letters, layer, object, `ShapeModelNo`, dome.
type Object = (String, usize, String, Option<i32>, Option<i32>);

/// A scenario's number, then every column's hash and number.
type Scenario = (i32, BTreeMap<u32, i32>);

#[derive(Default)]
pub(super) struct Placed {
    objects: BTreeMap<Object, u64>,
    /// Galaxy to the names of its zones.
    zones: BTreeMap<String, Vec<String>>,
    /// Galaxy to its scenarios.
    scenarios: BTreeMap<String, Vec<Scenario>>,
    unread: u64,
}

/// `JGadget::getHashCode`: the letters are signed.
fn hash(name: &str) -> u32 {
    let step = |h: u32, b: u8| h.wrapping_mul(31).wrapping_add(b as i8 as u32);
    name.bytes().fold(0, step)
}

struct Table<'a> {
    data: &'a [u8],
    rows: usize,
    rows_at: usize,
    row_size: usize,
    /// Hash to mask, offset, shift and type.
    columns: BTreeMap<u32, (u32, usize, u8, u8)>,
}

impl<'a> Table<'a> {
    fn parse(data: &'a [u8]) -> Option<Self> {
        let mut columns = BTreeMap::new();
        for i in 0..be32(data, 4)? {
            let at = 16 + i * 12;
            let place = usize::from(be16(data, at + 8)?);
            let column = (
                be32(data, at + 4)? as u32,
                place,
                *data.get(at + 10)?,
                *data.get(at + 11)?,
            );
            columns.insert(be32(data, at)? as u32, column);
        }
        let table = Table {
            data,
            rows: be32(data, 0)?,
            rows_at: be32(data, 8)?,
            row_size: be32(data, 12)?,
            columns,
        };
        let end = table.rows.checked_mul(table.row_size)?;
        (end.checked_add(table.rows_at)? <= data.len()).then_some(table)
    }

    fn number_at(&self, row: usize, column: u32) -> Option<i32> {
        let (mask, offset, shift, kind) = *self.columns.get(&column)?;
        let at = self.rows_at + row * self.row_size + offset;
        let raw = match kind {
            0 | 3 => be32(self.data, at)? as u32,
            4 => be16(self.data, at)?.into(),
            5 => (*self.data.get(at)?).into(),
            _ => return None,
        };
        let value = (raw & mask).checked_shr(shift.into())?;
        // The game extends the sign of whole short and byte columns.
        Some(match (kind, mask) {
            (4, 0xFFFF) => (value as i16).into(),
            (5, 0xFF) => (value as i8).into(),
            _ => value as i32,
        })
    }

    fn number(&self, row: usize, name: &str) -> Option<i32> {
        self.number_at(row, hash(name))
    }

    fn text(&self, row: usize, name: &str) -> Option<String> {
        let (_, offset, _, kind) = *self.columns.get(&hash(name))?;
        let mut at = self.rows_at + row * self.row_size + offset;
        match kind {
            1 => {}
            6 => {
                at = (self.rows_at + self.rows * self.row_size).checked_add(be32(self.data, at)?)?
            }
            _ => return None,
        }
        let text = self.data.get(at..)?;
        let end = text.iter().take(128).position(|b| *b == 0)?;
        Some(text[..end].escape_ascii().to_string().replace(' ', "\\x20"))
    }
}

impl Placed {
    /// Any table of the disc. Takes what it knows by its path.
    pub fn add(&mut self, path: &str, data: &[u8]) {
        let path = path.to_ascii_lowercase();
        let Some(rest) = path.strip_prefix("stagedata/") else {
            return;
        };
        let parts: Vec<&str> = rest.split('/').collect();
        let known = match parts[..] {
            [zone, .., "jmp", "placement" | "mapparts", layer, _] => LAYERS
                .iter()
                .position(|l| *l == layer)
                .map(|layer| self.objects(zone, layer, data)),
            [galaxy, .., "zonelist.bcsv"] => Some(self.zones(galaxy, data)),
            [galaxy, .., "scenariodata.bcsv"] => Some(self.scenarios(galaxy, data)),
            _ => None,
        };
        if known == Some(None) {
            self.unread += 1;
        }
    }

    fn objects(&mut self, archive: &str, layer: usize, data: &[u8]) -> Option<()> {
        let zone = archive.strip_suffix(".arc").unwrap_or(archive);
        let table = Table::parse(data)?;
        for row in 0..table.rows {
            // As `MR::getObjectName`.
            let name = table
                .text(row, "type")
                .or_else(|| table.text(row, "name"))?;
            let shape = table.number(row, "ShapeModelNo").filter(|n| *n != -1);
            let dome = BY_DOME.contains(&name.as_str());
            let dome = dome.then(|| table.number(row, "Obj_arg0")).flatten();
            let key = (zone.into(), layer, name, shape, dome);
            *self.objects.entry(key).or_default() += 1;
        }
        Some(())
    }

    fn zones(&mut self, galaxy: &str, data: &[u8]) -> Option<()> {
        let table = Table::parse(data)?;
        let names = (0..table.rows).map(|row| table.text(row, "ZoneName"));
        self.zones
            .insert(galaxy.into(), names.collect::<Option<_>>()?);
        Some(())
    }

    fn scenarios(&mut self, galaxy: &str, data: &[u8]) -> Option<()> {
        let table = Table::parse(data)?;
        let mut all = Vec::new();
        for row in 0..table.rows {
            let columns = table.columns.keys();
            let numbers = columns.filter_map(|c| Some((*c, table.number_at(row, *c)?)));
            all.push((table.number(row, "ScenarioNo")?, numbers.collect()));
        }
        self.scenarios.insert(galaxy.into(), all);
        Some(())
    }

    pub fn write(&self) -> String {
        let mut out = String::from(
            "# From gxprep census. Has names of zones and objects.\n\
             # scenario: galaxy, its number, then its zones, each with a hex number whose bits are the layers it shows\n\
             # placed: zone, layer, object, ShapeModelNo, dome, how many\n",
        );
        let _ = writeln!(out, "# {} tables could not be read", self.unread);
        for (galaxy, scenarios) in &self.scenarios {
            for (number, columns) in scenarios {
                let _ = write!(out, "scenario {galaxy} {number}");
                for zone in self.zones.get(galaxy).into_iter().flatten() {
                    // `ScenarioDataFunction`: the common layer always, the others from the column with the zone's name.
                    let layers = columns.get(&hash(zone)).map_or(0, |n| *n as u32);
                    let _ = write!(out, " {zone}={:x}", u64::from(layers) << 1 | 1);
                }
                out.push('\n');
            }
        }
        let or_none = |n: &Option<i32>| n.map_or("-".into(), |n| n.to_string());
        for ((zone, layer, name, shape, dome), count) in &self.objects {
            let (shape, dome) = (or_none(shape), or_none(dome));
            let name = if name.is_empty() { "?" } else { name };
            let _ = writeln!(out, "placed {zone} {layer} {name} {shape} {dome} {count}");
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Columns by name and type, 4 bytes each, and rows of numbers or texts.
    fn table(columns: &[(&str, u8)], rows: &[&[Result<i32, &str>]]) -> Vec<u8> {
        let word = |out: &mut Vec<u8>, v: usize| out.extend((v as u32).to_be_bytes());
        let mut out = Vec::new();
        let row = columns.len() * 4;
        for v in [rows.len(), columns.len(), 16 + columns.len() * 12, row] {
            word(&mut out, v);
        }
        for (i, (name, kind)) in columns.iter().enumerate() {
            word(&mut out, hash(name) as usize);
            word(&mut out, 0xFFFF_FFFF);
            out.extend([0, i as u8 * 4, 0, *kind]);
        }
        let mut texts = Vec::new();
        for value in rows.iter().copied().flatten() {
            match value {
                Ok(n) => word(&mut out, *n as usize),
                Err(text) => {
                    word(&mut out, texts.len());
                    texts.extend(text.bytes().chain([0]));
                }
            }
        }
        out.extend(texts);
        out
    }

    #[test]
    fn a_galaxy_with_two_zones() {
        let mut placed = Placed::default();
        let zones = table(&[("ZoneName", 6)], &[&[Err("AGalaxy")], &[Err("BZone")]]);
        placed.add(
            "StageData/AGalaxy/AGalaxyScenario.arc/ZoneList.bcsv",
            &zones,
        );
        let scenarios = table(
            &[("ScenarioNo", 0), ("BZone", 0)],
            &[&[Ok(1), Ok(0)], &[Ok(2), Ok(5)]],
        );
        // The game's path has the galaxy's folder first.
        placed.add(
            "StageData/AGalaxy/AGalaxyScenario.arc/ScenarioData.bcsv",
            &scenarios,
        );
        let objects = table(
            &[
                ("name", 6),
                ("Obj_arg0", 0),
                ("ShapeModelNo", 0),
                ("Secret", 0),
            ],
            &[
                &[Err("Coin"), Ok(77), Ok(-1), Ok(1234)],
                &[Err("Coin"), Ok(78), Ok(-1), Ok(1234)],
                &[Err("AstroDome"), Ok(3), Ok(-1), Ok(1234)],
                &[Err("MercatorFixParts"), Ok(0), Ok(4), Ok(1234)],
            ],
        );
        placed.add("StageData/BZone.arc/jmp/Placement/LayerB/ObjInfo", &objects);
        placed.add("StageData/BZone.arc/jmp/Start/LayerB/StartInfo", &objects);
        let text = placed.write();
        let lines: Vec<_> = text.lines().filter(|l| !l.starts_with('#')).collect();
        let expected = [
            "scenario agalaxy 1 AGalaxy=1 BZone=1",
            "scenario agalaxy 2 AGalaxy=1 BZone=b",
            "placed bzone 2 AstroDome - 3 1",
            "placed bzone 2 Coin - - 2",
            "placed bzone 2 MercatorFixParts 4 - 1",
        ];
        assert_eq!(lines, expected);
        assert!(!text.contains("77") && !text.contains("1234"));
        for at in 0..objects.len() {
            let _ = Table::parse(&objects[..at]);
            let mut bad = objects.clone();
            bad[at] = 0xFF;
            placed.add("StageData/C.arc/jmp/MapParts/Common/MapPartsInfo", &bad);
        }
        let _ = placed.write();
    }
}
