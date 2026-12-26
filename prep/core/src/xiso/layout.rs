//! Where everything goes, worked out from names and sizes.

use std::collections::btree_map::{BTreeMap, Entry as Slot};

use super::{Entry, XisoError, MAX_NAME, MAX_PATH, SECTOR};

pub(super) const DESCRIPTOR_SECTOR: u64 = 32;
const MAGIC: &[u8; 20] = b"MICROSOFT*XBOX*MEDIA";
/// Images are padded to a multiple of this, as other xiso tools do.
const IMAGE_ALIGN: u64 = 32 * SECTOR;
/// Bytes of a directory entry before its name.
const HEADER: usize = 14;
/// Child links are 16-bit counts of 4 bytes, and 0xFFFF means "nothing here".
const MAX_LINK: usize = 0xFFFE;
const ATTR_FOLDER: u8 = 0x10;
const ATTR_FILE: u8 = 0x20;

/// A planned image. [`super::XisoWriter`] writes it.
#[derive(Debug)]
pub struct Layout {
    /// The volume descriptor and every directory table.
    pub(super) head: Vec<u8>,
    /// In the order their data is written.
    pub(super) files: Vec<PlacedFile>,
    image_size: u64,
}

#[derive(Debug)]
pub(super) struct PlacedFile {
    pub entry: usize,
    pub path: String,
    pub size: u32,
    pub sector: u32,
}

enum Node {
    Folder(usize),
    File { entry: usize, size: u32 },
}

#[derive(Default)]
struct Folder {
    /// By uppercased name: the order the Xbox searches in. The value keeps the name as given.
    children: BTreeMap<Vec<u8>, (String, Node)>,
    /// Given path up to and including this folder.
    path: String,
}

/// One folder's table: where each child's entry is, and the tree links.
struct Table {
    /// Offset, left child and right child of each child, in name order.
    slots: Vec<(usize, Option<usize>, Option<usize>)>,
    /// Whole sectors.
    size: usize,
    sector: u32,
}

impl Layout {
    /// `filetime` is the image's timestamp (Windows FILETIME). The same input gives the same image, in whatever
    /// order the entries come.
    pub fn new(entries: &[Entry], filetime: u64) -> Result<Layout, XisoError> {
        Self::plan(entries, filetime, false)
    }

    /// The same, but the files' data lies in the order of the entries. So where one starts depends only on those before it.
    pub fn in_order(entries: &[Entry], filetime: u64) -> Result<Layout, XisoError> {
        Self::plan(entries, filetime, true)
    }

    fn plan(entries: &[Entry], filetime: u64, in_order: bool) -> Result<Layout, XisoError> {
        let folders = tree(entries)?;

        // Folders breadth first, children in name order, so input order doesn't show.
        let mut order = vec![0];
        let mut next = 0;
        while let Some(&folder) = order.get(next) {
            for (_, node) in folders[folder].children.values() {
                if let Node::Folder(child) = node {
                    order.push(*child);
                }
            }
            next += 1;
        }

        let mut sector = DESCRIPTOR_SECTOR + 1;
        let mut tables: Vec<Option<Table>> = folders.iter().map(|_| None).collect();
        for &i in &order {
            let mut table = table(&folders[i])?;
            table.sector = sector32(sector)?;
            sector += table.size as u64 / SECTOR;
            tables[i] = Some(table);
        }

        let mut files = Vec::new();
        for &i in &order {
            for (name, node) in folders[i].children.values() {
                if let Node::File { entry, size } = *node {
                    files.push(PlacedFile {
                        entry,
                        path: join(&folders[i].path, name),
                        size,
                        sector: 0,
                    });
                }
            }
        }
        if in_order {
            files.sort_by_key(|f| f.entry);
        }
        // An empty file has no sectors.
        let mut sectors = vec![0; entries.len()];
        for f in files.iter_mut().filter(|f| f.size != 0) {
            f.sector = sector32(sector)?;
            sectors[f.entry] = f.sector;
            sector += (f.size as u64).div_ceil(SECTOR);
        }
        let image_size = (sector * SECTOR).next_multiple_of(IMAGE_ALIGN);
        sector32(image_size / SECTOR)?;

        let root = tables[0].as_ref().ok_or(XisoError::ImageTooBig)?;
        let mut head = descriptor(root.sector, root.size as u32, filetime);
        for &i in &order {
            let Some(table) = &tables[i] else { continue };
            let start = head.len();
            head.resize(start + table.size, 0xFF);
            let out = &mut head[start..];
            let children = folders[i].children.values();
            for ((name, node), &(at, left, right)) in children.zip(&table.slots) {
                let (first, size, attributes) = match node {
                    Node::Folder(child) => {
                        let t = tables[*child].as_ref().ok_or(XisoError::ImageTooBig)?;
                        (t.sector, t.size as u32, ATTR_FOLDER)
                    }
                    Node::File { entry, size } => (sectors[*entry], *size, ATTR_FILE),
                };
                let link = |child: Option<usize>| {
                    child
                        .map_or(0, |c| (table.slots[c].0 / 4) as u16)
                        .to_le_bytes()
                };
                let e = &mut out[at..at + HEADER + name.len()];
                e[0..2].copy_from_slice(&link(left));
                e[2..4].copy_from_slice(&link(right));
                e[4..8].copy_from_slice(&first.to_le_bytes());
                e[8..12].copy_from_slice(&size.to_le_bytes());
                e[12] = attributes;
                e[13] = name.len() as u8;
                e[HEADER..].copy_from_slice(name.as_bytes());
            }
        }

        Ok(Layout {
            head,
            files,
            image_size,
        })
    }

    /// Size of the finished image in bytes.
    pub fn image_size(&self) -> u64 {
        self.image_size
    }
}

fn sector32(sector: u64) -> Result<u32, XisoError> {
    u32::try_from(sector).map_err(|_| XisoError::ImageTooBig)
}

fn join(folder: &str, name: &str) -> String {
    if folder.is_empty() {
        name.into()
    } else {
        format!("{folder}/{name}")
    }
}

fn good_name(name: &str) -> bool {
    (1..=MAX_NAME).contains(&name.len())
        && name != "."
        && name != ".."
        && name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b" !#$%&'()-.@[]^_`{}~".contains(&b))
}

/// The folders, root first.
fn tree(entries: &[Entry]) -> Result<Vec<Folder>, XisoError> {
    let mut folders = vec![Folder::default()];
    for (index, entry) in entries.iter().enumerate() {
        let path = entry.path;
        if path.len() > MAX_PATH || !path.split('/').all(good_name) {
            return Err(XisoError::BadName(path.into()));
        }
        let duplicate = || XisoError::Duplicate(path.into());
        let mut folder = 0;
        let mut names = path.split('/').peekable();
        let mut end = 0;
        while let Some(name) = names.next() {
            end += name.len() + usize::from(end != 0);
            let last = names.peek().is_none();
            let count = folders.len();
            let mut new_folder = false;
            match folders[folder]
                .children
                .entry(name.as_bytes().to_ascii_uppercase())
            {
                Slot::Vacant(slot) => {
                    let node = match entry.size {
                        Some(size) if last => Node::File {
                            entry: index,
                            size: u32::try_from(size)
                                .map_err(|_| XisoError::FileTooBig(path.into()))?,
                        },
                        _ => {
                            new_folder = true;
                            Node::Folder(count)
                        }
                    };
                    slot.insert((name.into(), node));
                    folder = count;
                }
                Slot::Occupied(slot) => match slot.get() {
                    // The same folder again, spelled the same way.
                    (old, Node::Folder(child))
                        if old == name && !(last && entry.size.is_some()) =>
                    {
                        folder = *child;
                    }
                    _ => return Err(duplicate()),
                },
            }
            if new_folder {
                folders.push(Folder {
                    children: BTreeMap::new(),
                    path: path[..end].into(),
                });
            }
        }
    }
    Ok(folders)
}

/// Builds a balanced search tree over the folder's names and places it in preorder, so the root is at offset 0.
/// No entry crosses a sector boundary.
fn table(folder: &Folder) -> Result<Table, XisoError> {
    let lengths: Vec<usize> = folder
        .children
        .values()
        .map(|(name, _)| (HEADER + name.len()).next_multiple_of(4))
        .collect();
    let mut slots = vec![(0, None, None); lengths.len()];
    let mut end = 0;
    place(0, &lengths, &mut slots, &mut end);
    if slots.iter().any(|s| s.0 / 4 > MAX_LINK) {
        return Err(XisoError::FolderFull(folder.path.clone()));
    }
    Ok(Table {
        slots,
        // An empty folder is one sector of 0xFF.
        size: end.max(1).next_multiple_of(SECTOR as usize),
        sector: 0,
    })
}

/// Places the subtree over `lengths[first..]` of the slice given and returns its root. Recurses to the tree's
/// height only.
fn place(
    first: usize,
    lengths: &[usize],
    slots: &mut [(usize, Option<usize>, Option<usize>)],
    end: &mut usize,
) -> Option<usize> {
    if lengths.is_empty() {
        return None;
    }
    let middle = lengths.len() / 2;
    let sector = SECTOR as usize;
    if *end % sector + lengths[middle] > sector {
        *end = end.next_multiple_of(sector);
    }
    let at = *end;
    *end += lengths[middle];
    let left = place(first, &lengths[..middle], slots, end);
    let right = place(first + middle + 1, &lengths[middle + 1..], slots, end);
    slots[first + middle] = (at, left, right);
    Some(first + middle)
}

fn descriptor(root_sector: u32, root_size: u32, filetime: u64) -> Vec<u8> {
    let mut d = vec![0; SECTOR as usize];
    d[..20].copy_from_slice(MAGIC);
    d[20..24].copy_from_slice(&root_sector.to_le_bytes());
    d[24..28].copy_from_slice(&root_size.to_le_bytes());
    d[28..36].copy_from_slice(&filetime.to_le_bytes());
    d[SECTOR as usize - 20..].copy_from_slice(MAGIC);
    d
}
