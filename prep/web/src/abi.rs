//! The functions `core.js` calls, and the ones it provides. Keep the two in step.
//!
//! Bytes go in through numbered buffers that live here ([`gx_input`]) and come out through the imports, so no exported
//! function takes a pointer. A call that fails has sent its message through `text` first.

use std::cell::{Cell, RefCell};
use std::io::{self, Read};

use gxprep_core::conv::Companions;
use gxprep_core::disc::{validate, Disc, Input, Key};
use gxprep_core::pack::format::Kind;
use gxprep_core::pack::sha1::{hex, DIGEST_SIZE};
use gxprep_core::pack::{FileMeta, PackWriter, PartSink, SceneList, WriterOptions};
use gxprep_core::plan::{self, Planned, Source};
use gxprep_core::xiso::PackImage;

use crate::steps::{self, Extracted, Files, Image};

mod js {
    #[link(wasm_import_module = "gx")]
    extern "C" {
        pub fn size(file: u32) -> f64;
        /// 0 is good, 1 not found, 2 not allowed, 3 anything else.
        pub fn read(file: u32, offset: f64, to: *mut u8, len: usize) -> u32;
        pub fn progress(done: f64, total: f64);
        pub fn text(what: u32, at: *const u8, len: usize);
        pub fn output(
            path: *const u8,
            path_len: usize,
            kind: u32,
            flags: u32,
            data: *const u8,
            len: usize,
        );
        /// The next bytes of the file being added to the pack. 0 at its end.
        pub fn pull(to: *mut u8, len: usize) -> usize;
        pub fn write(part: u32, offset: f64, data: *const u8, len: usize);
    }
}

// What a text is.
const ERROR: u32 = 0;
const BUG: u32 = 1;
const SUMMARY: u32 = 2;
const NOTE: u32 = 3;
const GOOD_NOTE: u32 = 4;
const PATH: u32 = 5;
const ROOT: u32 = 6;
const SKIPPED: u32 = 7;

fn text(what: u32, text: &str) {
    // SAFETY: the page copies the text before it returns. The same goes for every pointer below.
    unsafe { js::text(what, text.as_ptr(), text.len()) }
}

/// Sends the message of a failure. True if there was none.
fn done<T>(result: Result<T, impl ToString>) -> bool {
    if let Err(e) = &result {
        text(ERROR, &e.to_string());
    }
    result.is_ok()
}

#[derive(Clone)]
struct Chosen;

impl Files for Chosen {
    fn size(&self, file: u32) -> u64 {
        unsafe { js::size(file) as u64 }
    }

    fn read(&self, file: u32, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        match unsafe { js::read(file, offset as f64, buf.as_mut_ptr(), buf.len()) } {
            0 => Ok(()),
            1 => Err(io::ErrorKind::NotFound.into()),
            2 => Err(io::ErrorKind::PermissionDenied.into()),
            _ => Err(io::Error::other("reading failed")),
        }
    }
}

struct Pulled;

impl Read for Pulled {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        Ok(unsafe { js::pull(buf.as_mut_ptr(), buf.len()) })
    }
}

struct Saved;

impl PartSink for Saved {
    fn write_at(&mut self, part: u32, offset: u64, data: &[u8]) -> io::Result<()> {
        // A write that fails later stops the whole job from the page's side.
        unsafe { js::write(part, offset as f64, data.as_ptr(), data.len()) };
        Ok(())
    }
}

/// Where the pack goes: files of its own, or an Xbox ISO.
enum Parts {
    Files(Saved),
    Image(PackImage<Saved>),
}

impl PartSink for Parts {
    fn write_at(&mut self, part: u32, offset: u64, data: &[u8]) -> io::Result<()> {
        match self {
            Parts::Files(f) => f.write_at(part, offset, data),
            Parts::Image(i) => i.write_at(part, offset, data),
        }
    }
}

/// An image that has Galaxy-Box's own files already. They are the last of the chosen files, from `first` on.
fn image(first: u32, names: &str, part_bytes: u64) -> io::Result<Parts> {
    let own: Vec<_> = (first..)
        .zip(names.split('\0'))
        .map(|(file, name)| (name.to_string(), Chosen.size(file)))
        .collect();
    let mut image = PackImage::new(Saved, own.clone(), part_bytes)?;
    let mut piece = vec![0; 1 << 20];
    for (n, (_, size)) in own.iter().enumerate() {
        let mut at = 0;
        while at < *size {
            let length = (size - at).min(piece.len() as u64) as usize;
            Chosen.read(first + n as u32, at, &mut piece[..length])?;
            image.own(n, at, &piece[..length])?;
            at += length as u64;
        }
    }
    Ok(Parts::Image(image))
}

thread_local! {
    static INPUTS: [RefCell<Vec<u8>>; 4] = const { [const { RefCell::new(Vec::new()) }; 4] };
    static DISC: RefCell<Option<Disc>> = const { RefCell::new(None) };
    /// Whether `main.dol` goes into the pack.
    static HAS_PROGRAM: Cell<bool> = const { Cell::new(true) };
    /// `main.dol`, once there is a plan. Empty for a test disc.
    static PROGRAM: RefCell<Vec<u8>> = const { RefCell::new(Vec::new()) };
    static PLAN: RefCell<Vec<Planned>> = const { RefCell::new(Vec::new()) };
    /// What files need of other files, kept for the whole pack.
    static COMPANIONS: RefCell<Companions<'static>> = RefCell::new(Companions::default());
    static PACK: Cell<Option<PackWriter<Parts>>> = const { Cell::new(None) };
}

/// Paths or one path; data of a file.
const PATHS: usize = 0;
const DATA: usize = 1;
/// SHA-1 of a test disc's program. Empty in the page that players get.
const TEST: usize = 2;
/// What goes along with a file, from [`gx_companion`].
const COMPANION: usize = 3;

fn take(input: usize) -> Vec<u8> {
    INPUTS.with(|i| i[input].take())
}

fn take_text(input: usize) -> String {
    String::from_utf8_lossy(&take(input)).into_owned()
}

#[no_mangle]
pub extern "C" fn gx_start() {
    std::panic::set_hook(Box::new(|info| text(BUG, &info.to_string())));
}

/// Makes room for an input and says where to put it. The next call that uses the input frees it.
#[no_mangle]
pub extern "C" fn gx_input(input: usize, len: usize) -> *mut u8 {
    INPUTS.with(|i| {
        let mut buffer = i[input].borrow_mut();
        *buffer = vec![0; len];
        buffer.as_mut_ptr()
    })
}

/// Checks the dump. `folder`: the files are an extracted disc, with their paths in input 0. `key`: the key file's
/// contents are in input 1. Gives 0 if it passed, 1 if not, 2 if another key file could help.
#[no_mangle]
pub extern "C" fn gx_check(folder: bool, key: bool) -> u32 {
    let input = match folder {
        true => Input::Folder(Box::new(Extracted::new(Chosen, &take_text(PATHS)))),
        false => Input::Image(Box::new(Image(Chosen))),
    };
    let mut test_dol = take(TEST);
    // A made-up program has none of the game's data in it. One byte more asks for it all the same, to see it refused.
    HAS_PROGRAM.set(test_dol.len() != DIGEST_SIZE);
    test_dol.truncate(DIGEST_SIZE);
    let result = steps::target(test_dol.try_into().ok()).and_then(|target| {
        let mut file = take(DATA);
        let key = key.then(|| Key::from_file(&file)).transpose();
        // The key is held no longer than it's used.
        file.fill(0);
        validate(input, key?.as_ref(), &target, &mut |p| unsafe {
            js::progress(p.done as f64, p.total as f64)
        })
    });
    match result {
        Ok((disc, report)) => {
            let (line, notes) = steps::describe(&disc, &report);
            text(SUMMARY, &line);
            for (good, note) in notes {
                text(if good { GOOD_NOTE } else { NOTE }, &note);
            }
            DISC.set(Some(disc));
            0
        }
        Err(e) => {
            text(ERROR, &e.to_string());
            1 + steps::about_key(&e) as u32
        }
    }
}

/// How many files the pack is made from, after a check that passed. -1 if it can't be made. Sends the path of each
/// file that is left out on purpose.
#[no_mangle]
pub extern "C" fn gx_plan() -> i32 {
    let plan = DISC.with_borrow_mut(|disc| {
        let disc = disc.as_mut().ok_or("no disc is open")?;
        if HAS_PROGRAM.get() {
            PROGRAM.set(disc.main_dol().map_err(|e| e.to_string())?);
        }
        plan::plan(disc, HAS_PROGRAM.get(), &SceneList::default())
    });
    match plan {
        Ok(plan) => {
            for (path, _) in &plan.skipped {
                text(SKIPPED, path);
            }
            let files = plan.files.len() as i32;
            PLAN.set(plan.files);
            files
        }
        Err(e) => {
            text(ERROR, &e);
            -1
        }
    }
}

/// Sends the path of a file of the plan and gives its size.
#[no_mangle]
pub extern "C" fn gx_file(n: usize) -> u32 {
    PLAN.with_borrow(|plan| {
        let file = &plan[n];
        text(PATH, &file.path);
        match file.source {
            Source::File(i) => DISC.with_borrow(|d| d.as_ref().map_or(0, |d| d.files()[i].size)),
            Source::Program => PROGRAM.with_borrow(Vec::len) as u32,
        }
    })
}

/// Reads part of a file of the plan into input 1 and says where that is. 0 if it failed.
#[no_mangle]
pub extern "C" fn gx_piece(n: usize, offset: u32, len: usize) -> *const u8 {
    let source = PLAN.with_borrow(|plan| plan[n].source);
    INPUTS.with(|i| {
        let mut buffer = i[DATA].borrow_mut();
        buffer.resize(len, 0);
        let read = match source {
            Source::File(i) => DISC.with_borrow_mut(|d| match d {
                Some(d) => d
                    .read_file(i, offset as u64, &mut buffer)
                    .map_err(|e| e.to_string()),
                None => Err("no disc is open".into()),
            }),
            Source::Program => PROGRAM.with_borrow(|program| {
                buffer.copy_from_slice(&program[offset as usize..][..len]);
                Ok(())
            }),
        };
        match done(read) {
            true => buffer.as_ptr(),
            false => std::ptr::null(),
        }
    })
}

/// Sends what has to go along with a file of the plan to the worker that converts it, through `output`. Most files need
/// nothing, and then nothing is sent.
#[no_mangle]
pub extern "C" fn gx_companion(n: usize) -> bool {
    let found = PLAN.with_borrow(|plan| {
        DISC.with_borrow_mut(|disc| {
            let disc = disc.as_mut().ok_or("no disc is open")?;
            COMPANIONS.with_borrow_mut(|c| plan::companion(c, plan, n, disc))
        })
    });
    if let Ok(Some(c)) = &found {
        unsafe { js::output("".as_ptr(), 0, 0, 0, c.as_ptr(), c.len()) }
    }
    done(found)
}

/// Converts the file in input 1, whose path is in input 0. `companion`: what goes along with it is in input 3. Sends
/// each result through `output`.
#[no_mangle]
pub extern "C" fn gx_convert(companion: bool) -> bool {
    let (path, data) = (take_text(PATHS), take(DATA));
    let companion = companion.then(|| take(COMPANION));
    done(steps::convert(
        &path,
        &data,
        companion.as_deref(),
        &mut |o| {
            let (p, d) = (&o.path, &o.data);
            let kind = o.kind.0 as u32;
            unsafe {
                js::output(
                    p.as_ptr(),
                    p.len(),
                    kind,
                    o.flags as u32,
                    d.as_ptr(),
                    d.len(),
                )
            };
            Ok(())
        },
    ))
}

/// `own`: for an Xbox ISO, the first of Galaxy-Box's own files, which are the last of the chosen files; their names are in input 0,
/// with zeros between them. Negative: no image, the parts themselves.
#[no_mangle]
pub extern "C" fn gx_pack_start(part_bytes: f64, own: i32) -> bool {
    let options = WriterOptions {
        part_data_bytes: part_bytes as u64,
        ..WriterOptions::default()
    };
    let out = match u32::try_from(own) {
        Ok(first) => image(first, &take_text(PATHS), options.part_data_bytes),
        Err(_) => Ok(Parts::Files(Saved)),
    };
    let writer = out
        .map_err(|e| e.to_string())
        .and_then(|out| PackWriter::new(out, &options).map_err(|e| e.to_string()));
    done(writer.map(|w| PACK.set(Some(w))))
}

/// Adds a file whose path is in input 0. Its data comes through `pull`.
#[no_mangle]
pub extern "C" fn gx_pack_add(kind: u16, flags: u8) -> bool {
    let path = take_text(PATHS);
    let Some(mut writer) = PACK.take() else {
        return done(Err::<(), _>("no pack is open"));
    };
    let meta = FileMeta {
        path: &path,
        scene: 0,
        kind: Kind(kind),
        flags,
    };
    let added = writer.add(&meta, &mut Pulled);
    PACK.set(Some(writer));
    done(added)
}

/// Writes the end of the pack and its headers, and sends the root hash. Gives the number of files, 0 if it failed.
#[no_mangle]
pub extern "C" fn gx_pack_finish() -> u32 {
    let Some(writer) = PACK.take() else {
        done(Err::<(), _>("no pack is open"));
        return 0;
    };
    let finished = writer.finish().map_err(|e| e.to_string());
    let finished = finished.and_then(|(summary, out)| match out {
        Parts::Files(_) => Ok(summary),
        Parts::Image(i) => i.finish().map(|_| summary).map_err(|e| e.to_string()),
    });
    match finished {
        Ok(summary) => {
            text(ROOT, &hex(&summary.root));
            summary.files
        }
        Err(e) => {
            text(ERROR, &e);
            0
        }
    }
}
