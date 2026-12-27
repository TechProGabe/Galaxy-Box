use super::check::check;
use super::mesh::{self, Mesh};
use super::pattern::{self, Pattern};
use super::testkit::*;
use super::{anim, model};
use crate::conv::tex::nv::NvFormat;
use crate::conv::tex::record::{self, Record};
use crate::conv::{convert, Input, Output};
use crate::pack::format::{Kind, FLAG_GPU};
use crate::pack::sha1::{hex, sha1};

fn le(b: &[u8], at: usize, size: usize) -> usize {
    b[at..at + size]
        .iter()
        .rev()
        .fold(0, |v, b| v << 8 | usize::from(*b))
}

fn be(b: &[u8], at: usize, size: usize) -> usize {
    b[at..at + size]
        .iter()
        .fold(0, |v, b| v << 8 | usize::from(*b))
}

/// A block of a converted file.
fn block<'a>(file: &'a [u8], tag: &[u8; 4]) -> Option<&'a [u8]> {
    let mut at = 32;
    for _ in 0..le(file, 12, 4) {
        let size = le(file, at + 4, 4);
        if file[at..at + 4].iter().rev().eq(tag) {
            return Some(&file[at..at + size]);
        }
        at += size;
    }
    None
}

fn source_block<'a>(file: &'a [u8], tag: &[u8; 4]) -> &'a [u8] {
    let mut at = 32;
    while file[at..at + 4] != tag[..] {
        at += be(file, at + 4, 4);
    }
    &file[at..at + be(file, at + 4, 4)]
}

fn mesh_of(m: &model::Model) -> Mesh {
    let b = block(&m.main, b"MSH1").unwrap();
    Mesh {
        cpu: b[32..].to_vec(),
        gpu: m.vertices.clone(),
        cmd: m.commands.clone(),
    }
}

/// Every triangle, in order, with its corners in order.
fn compare(name: &str, file: &[u8]) -> Mesh {
    let m = model::convert("made.bdl", file).unwrap_or_else(|e| panic!("{name}: {e}"));
    let mesh = mesh_of(&m);
    check(&mesh).unwrap();
    let (source, got) = (decode_source(file), decode_mesh(&mesh));
    assert_eq!(source.len(), got.len(), "{name}");
    for (n, (a, b)) in source.iter().zip(&got).enumerate() {
        assert_eq!(a.len(), b.len(), "{name}, shape {n}: triangles");
        for (t, (a, b)) in a.iter().zip(b).enumerate() {
            for (a, b) in a.iter().zip(b) {
                assert!(
                    close(a, b),
                    "{name}, shape {n}, triangle {t}:\n{a:?}\n{b:?}"
                );
            }
        }
    }
    mesh
}

fn attribute_sets() -> Vec<(&'static str, Vec<Attribute>)> {
    let a = attribute;
    vec![
        ("position only", vec![a(9, INDEX16, 1, F32, 0, 900.0)]),
        (
            "usual",
            vec![
                a(9, INDEX16, 1, F32, 0, 900.0),
                a(10, INDEX16, 0, F32, 0, 1.0),
                a(11, INDEX16, 1, 5, 0, 1.0),
                a(13, INDEX16, 1, S16, 10, 4.0),
            ],
        ),
        (
            "all short",
            vec![
                a(9, INDEX8, 1, S16, 5, 700.0),
                a(10, INDEX8, 0, S16, 14, 1.0),
                a(12, INDEX8, 0, 3, 0, 1.0),
                a(13, INDEX8, 1, F32, 0, 1.5),
                a(14, INDEX16, 1, F32, 0, 5000.0),
                a(20, INDEX8, 0, S16, 8, 4.0),
            ],
        ),
        (
            "tangents, one index",
            vec![
                a(9, INDEX16, 1, S16, 4, 900.0),
                a(25, INDEX16, 1, S16, 14, 1.0),
                a(13, INDEX16, 1, F32, 0, 7.5),
            ],
        ),
        (
            "tangents, three indices",
            vec![
                a(9, INDEX16, 1, F32, 0, 90.0),
                a(25, INDEX16, 2, F32, 0, 1.0),
                a(13, INDEX16, 1, 2, 6, 100.0),
            ],
        ),
        (
            "tangents, three short indices",
            vec![
                a(9, INDEX8, 1, S16, 0, 90.0),
                a(25, INDEX8, 2, S16, 14, 1.0),
                a(14, INDEX8, 1, 1, 5, 3.0),
            ],
        ),
        (
            "direct",
            vec![
                a(9, DIRECT, 1, F32, 0, 90.0),
                a(10, DIRECT, 0, 1, 6, 1.0),
                a(11, DIRECT, 1, 4, 0, 1.0),
                a(12, DIRECT, 1, 0, 0, 1.0),
                a(13, DIRECT, 1, 0, 7, 1.0),
                a(16, DIRECT, 1, 2, 15, 1.9),
            ],
        ),
        (
            "bytes and flat positions",
            vec![
                a(9, INDEX16, 0, 1, 2, 30.0),
                a(11, INDEX16, 1, 2, 0, 1.0),
                a(12, INDEX16, 1, 1, 0, 1.0),
            ],
        ),
        (
            "unsigned positions, long normals",
            vec![
                a(9, INDEX16, 1, 2, 1, 30000.0),
                a(10, INDEX16, 0, F32, 0, 2.5),
            ],
        ),
    ]
}

/// A model with a shape of every matrix type.
fn mixed(attributes: Vec<Attribute>, seed: u32) -> Spec {
    let mut s = spec(attributes);
    s.seed = seed;
    let mut r = Random(seed ^ 0x5555);
    let matrices = s.joints + s.envelopes;
    for (mtx_type, skinned) in [
        (0, false),
        (3, true),
        (1, false),
        (3, true),
        (2, false),
        (3, false),
    ] {
        let shape = random_shape(&mut r, s.elements, matrices, mtx_type, skinned);
        s.shapes.push(shape);
    }
    s
}

#[test]
fn triangles_are_those_of_the_source() {
    let mut drawn = 0;
    for (name, set) in attribute_sets() {
        for seed in 1..40 {
            let file = build(&mixed(set.clone(), seed));
            drawn += check(&compare(&format!("{name}, seed {seed}"), &file)).unwrap();
        }
    }
    assert!(drawn > 10_000, "{drawn}");
}

#[test]
fn attributes_may_differ_by_shape() {
    let mut s = mixed(attribute_sets()[1].1.clone(), 7);
    s.shapes[1].without = vec![11];
    s.shapes[2].without = vec![10, 13];
    s.shapes[3].tex_matrix = Some((0, 30));
    let mesh = compare("mixed attributes", &build(&s));
    assert!(le(&mesh.cpu, 46, 2) >= 3, "layouts");
}

/// 0xFF as a one-byte index: the last of 256 colors or coordinates, but no vertex at all as a position.
#[test]
fn the_highest_index_leaves_out_a_vertex_only_as_a_position() {
    let a = attribute;
    for (position, left_out) in [(INDEX16, false), (INDEX8, true)] {
        let mut s = spec(vec![
            a(9, position, 1, F32, 0, 900.0),
            a(10, INDEX8, 0, F32, 0, 1.0),
            a(11, INDEX8, 1, 5, 0, 1.0),
            a(13, INDEX8, 1, F32, 0, 1.0),
        ]);
        s.elements = 256;
        let list = |command: u8, elements: &[u16]| {
            (
                command,
                elements.iter().map(|e| (0, *e)).collect::<Vec<_>>(),
            )
        };
        s.shapes = vec![ShapeSpec {
            groups: vec![Group {
                primitives: vec![
                    list(0x98, &[1, 2, 255, 3, 4, 5]),
                    list(0x90, &[6, 7, 8, 255, 255, 255, 9, 10, 11]),
                ],
                ..Group::default()
            }],
            ..ShapeSpec::default()
        }];
        let file = build(&s);
        let triangles = decode_source(&file)[0].len();
        assert_eq!(triangles, if left_out { 3 + 2 } else { 4 + 2 });
        compare("highest index", &file);
    }
}

#[test]
fn both_primitives_are_chosen() {
    let strip = |n: u16| (0x98, (0..n).map(|i| (0, i)).collect::<Vec<_>>());
    let mut s = spec(vec![attribute(9, INDEX16, 1, F32, 0, 10.0)]);
    let shape = |primitives| ShapeSpec {
        groups: vec![Group {
            primitives,
            ..Group::default()
        }],
        ..ShapeSpec::default()
    };
    s.shapes = vec![
        shape(vec![strip(40)]),
        shape(vec![(0x90, (0..30).map(|i| (0, i)).collect())]),
    ];
    let mesh = compare("primitives", &build(&s));
    let batches = le(&mesh.cpu, 32, 4);
    assert_eq!(mesh.cpu[batches + 18], mesh::STRIP);
    assert_eq!(le(&mesh.cpu, batches + 4, 4), 40);
    assert_eq!(mesh.cpu[batches + 20 + 18], mesh::TRIANGLES);
    assert_eq!(le(&mesh.cpu, batches + 24, 4), 30);
}

#[test]
fn batches_hold_up_to_sixteen_matrices() {
    let mut s = spec(vec![attribute(9, INDEX16, 1, F32, 0, 10.0)]);
    let group = |first: u16| Group {
        table: (first..first + 8).collect(),
        primitives: vec![(0x90, (0..9).map(|i| (i as u8 % 8, i)).collect())],
        ..Group::default()
    };
    s.shapes = vec![ShapeSpec {
        mtx_type: 3,
        skinned: true,
        groups: vec![group(0), group(8), group(16)],
        ..ShapeSpec::default()
    }];
    let mesh = compare("palettes", &build(&s));
    let batches = le(&mesh.cpu, 32, 4);
    assert_eq!(le(&mesh.cpu, 48, 2), 2);
    assert_eq!(le(&mesh.cpu, batches + 16, 2), 16);
    assert_eq!(le(&mesh.cpu, batches + 14, 2), 2);
    assert_eq!(le(&mesh.cpu, batches + 20 + 16, 2), 8);
}

/// One shape with `n` vertices given directly, all different.
fn many(n: u32) -> Vec<u8> {
    let mut s = spec(vec![attribute(9, INDEX16, 1, F32, 0, 10.0)]);
    s.elements = u16::MAX;
    let list = |first: u32, count: u32| {
        let vertices = (first..first + count).map(|i| (0, (i % 65535) as u16));
        (0x90, vertices.collect())
    };
    let mut primitives = Vec::new();
    let mut first = 0;
    while first < n {
        let count = (n - first).min(30_000);
        primitives.push(list(first, count));
        first += count;
    }
    s.shapes = vec![ShapeSpec {
        groups: vec![Group {
            primitives,
            ..Group::default()
        }],
        ..ShapeSpec::default()
    }];
    build(&s)
}

#[test]
fn the_index_limits_hold() {
    let file = many(65_535);
    let m = model::convert("x", &file).unwrap();
    assert_eq!(check(&mesh_of(&m)), Ok(21_845));
    // One group that doesn't fit one batch.
    let e = model::convert("x", &many(150_000)).unwrap_err();
    assert!(e.contains("43,690"), "{e}");

    // Direct positions aren't limited by their index, so there can be too many.
    let mut s = spec(vec![attribute(9, DIRECT, 1, F32, 0, 1000.0)]);
    s.elements = 65_535;
    let group = |matrix| Group {
        use_matrix: matrix,
        primitives: vec![(0x90, (0..60_000).map(|i| (0, i)).collect())],
        ..Group::default()
    };
    s.shapes = vec![ShapeSpec {
        groups: vec![group(0)],
        ..ShapeSpec::default()
    }];
    assert!(model::convert("x", &build(&s)).is_ok());
    s.attributes.push(attribute(13, INDEX16, 1, F32, 0, 90.0));
    s.shapes[0].skinned = true;
    s.shapes[0].mtx_type = 3;
    s.shapes[0].groups = vec![group(0), group(0)];
    s.shapes[0].groups[0].table = vec![0];
    // The same vertices with a second row of the palette.
    s.shapes[0].groups[1].table = vec![1];
    let e = model::convert("x", &build(&s)).unwrap_err();
    assert!(e.contains("65,535"), "{e}");
}

#[test]
fn cull_spheres_hold_every_vertex() {
    for seed in 1..30 {
        let file = build(&mixed(attribute_sets()[1].1.clone(), seed));
        let mesh = mesh_of(&model::convert("x", &file).unwrap());
        for (n, triangles) in decode_source(&file).iter().enumerate() {
            let at = le(&mesh.cpu, 24, 4) + n * 40;
            let f = |i: usize| f32::from_bits(le(&mesh.cpu, at + 24 + i * 4, 4) as u32);
            let (center, radius) = ([f(0), f(1), f(2)], f64::from(f(3)));
            let matrices: std::collections::BTreeSet<_> =
                triangles.iter().flatten().map(|c| c.matrix).collect();
            if matrices.len() > 1 || triangles.is_empty() {
                assert_eq!(radius, -1.0);
            }
            if radius < 0.0 {
                continue;
            }
            // A billboard turns around its origin.
            if matches!(mesh.cpu[at + 20], 1 | 2) {
                assert_eq!(center, [0.0; 3]);
            }
            for c in triangles.iter().flatten() {
                let d: f64 = (0..3)
                    .map(|i| (f64::from(c.position[i]) - f64::from(center[i])).powi(2))
                    .sum();
                assert!(d.sqrt() <= radius * (1.0 + 1e-12));
            }
        }
    }
}

#[test]
fn source_positions_only_for_fur() {
    let mut s = mixed(attribute_sets()[1].1.clone(), 3);
    assert_eq!(le(&compare("no fur", &build(&s)).cpu, 8, 4), 0);
    s.material = "BodyFur_v";
    let file = build(&s);
    let mesh = compare("fur", &file);
    assert_eq!(le(&mesh.cpu, 8, 4), 1);
    let vtx = source_block(&file, b"VTX1");
    let source = le(&mesh.cpu, 52, 4);
    for n in 0..le(&mesh.cpu, 44, 2) {
        let shape = le(&mesh.cpu, 24, 4) + n * 40;
        let layout = le(&mesh.cpu, 28, 4) + le(&mesh.cpu, shape + 10, 2) * 48;
        for v in 0..le(&mesh.cpu, shape + 8, 2) {
            let index = le(&mesh.cpu, source + (le(&mesh.cpu, shape + 4, 4) + v) * 2, 2);
            let at = le(&mesh.cpu, shape, 4) + v * usize::from(mesh.cpu[layout]);
            for i in 0..3 {
                let original = be(vtx, be(vtx, 0x0C, 4) + index * 12 + i * 4, 4);
                assert_eq!(le(&mesh.gpu, at + i * 4, 4), original);
            }
        }
    }
    s.attributes[0].access = DIRECT;
    assert!(model::convert("x", &build(&s)).is_err());
}

/// Numbers of `size` bytes at an offset, and at the same offset in the source.
#[track_caller]
fn same(source: &[u8], got: &[u8], at: usize, size: usize, count: usize) {
    for i in 0..count {
        let at = at + i * size;
        assert_eq!(be(source, at, size), le(got, at, size), "at {at:#x}");
    }
}

#[test]
fn the_other_blocks_are_swapped_in_place() {
    for kind in [b"J3D2bdl4", b"J3D2bmd3", b"J3D2bmd2"] {
        let mut s = mixed(attribute_sets()[1].1.clone(), 5);
        s.kind = kind;
        let file = build(&s);
        let m = model::convert("x", &file).unwrap();
        assert!(m.main.starts_with(b"2D3J"));
        assert_eq!(le(&m.main, 8, 4), m.main.len());
        for gone in [b"VTX1", b"SHP1", b"MDL3"] {
            assert!(block(&m.main, gone).is_none());
        }
        let pair = |tag| (source_block(&file, tag), block(&m.main, tag).unwrap());

        let (a, b) = pair(b"INF1");
        same(a, b, 8, 2, 1);
        same(a, b, 0xC, 4, 3);
        same(a, b, be(a, 0x14, 4), 2, 20);

        let (a, b) = pair(b"EVP1");
        same(a, b, 8, 2, 1);
        same(a, b, 0xC, 4, 4);
        same(a, b, be(a, 0xC, 4), 1, 5);
        same(a, b, be(a, 0x10, 4), 2, 8);
        same(a, b, be(a, 0x14, 4), 4, 8);
        same(a, b, be(a, 0x18, 4), 4, 24 * 12);

        let (a, b) = pair(b"DRW1");
        same(a, b, 8, 2, 1);
        same(a, b, be(a, 0xC, 4), 1, 34);
        same(a, b, be(a, 0x10, 4), 2, 34);

        let (a, b) = pair(b"JNT1");
        for j in 0..24 {
            let at = be(a, 0xC, 4) + j * 0x40;
            same(a, b, at, 2, 1);
            same(a, b, at + 2, 1, 1);
            same(a, b, at + 4, 4, 3);
            same(a, b, at + 0x10, 2, 3);
            same(a, b, at + 0x18, 4, 10);
        }
        same(a, b, be(a, 0x10, 4), 2, 24);
        same(a, b, be(a, 0x14, 4), 2, 50);

        let old = kind == b"J3D2bmd2";
        let (a, b) = pair(if old { b"MAT2" } else { b"MAT3" });
        let field = |new: usize, before: usize| be(a, if old { before } else { new }, 4);
        same(a, b, field(0x1C, 0x18), 4, 1); // cull mode
        same(a, b, field(0x20, 0x1C), 1, 8); // material colors
        let matrix = field(0x40, 0x34) + 7 * 0x64;
        same(a, b, matrix, 1, 4);
        same(a, b, matrix + 4, 4, 5);
        same(a, b, matrix + 0x18, 2, 1);
        same(a, b, matrix + 0x1C, 4, 18);
        same(a, b, field(0x48, 0x3C), 2, 8); // texture numbers
        same(a, b, field(0x50, 0x44), 2, 16); // registers
        same(a, b, field(0x5C, 0x50), 1, 320); // stages
        let fog = field(0x68, 0x5C);
        same(a, b, fog, 1, 2);
        same(a, b, fog + 2, 2, 1);
        same(a, b, fog + 4, 4, 4);
        same(a, b, fog + 0x14, 1, 4);
        same(a, b, fog + 0x18, 2, 10);
        same(a, b, field(0x80, 0x74) + 4, 4, 3); // bump scale
        let init = be(a, 0xC, 4);
        same(a, b, init, 1, 8);
        same(a, b, init + if old { 0x14 } else { 0x28 }, 2, 8);
        same(a, b, init + if old { 0x70 } else { 0x84 }, 2, 12);
        same(a, b, init + if old { 0x130 } else { 0x144 }, 2, 4);
        if !old {
            let ind = be(a, 0x18, 4);
            same(a, b, ind, 1, 0x14);
            same(a, b, ind + 0x14, 4, 6);
            same(a, b, ind + 0x2C, 1, 4);
        }
    }
}

#[test]
fn textures_become_records() {
    let file = build(&mixed(attribute_sets()[1].1.clone(), 5));
    let m = model::convert("x", &file).unwrap();
    let tex = block(&m.main, b"TEX1").unwrap();
    assert_eq!(le(tex, 8, 2), 4);
    let first = le(tex, 0xC, 4);
    let names = le(tex, 0x10, 4);
    assert_eq!(le(tex, names, 2), 4);
    let name = names + le(tex, names + 4 + 3 * 4 + 2, 2);
    assert!(tex[name..].starts_with(b"bodyNormal\0"));
    let record = |i: usize| first + i * 32 + le(tex, first + i * 32 + 0x1C, 4);
    // The third is the first under another name.
    assert_eq!(record(0), record(2));
    assert_ne!(record(0), record(1));
    assert!((record(3) + 64) <= names && !m.pixels.is_empty());
}

#[test]
fn normal_maps_beside_the_model() {
    let names = model::normal_maps(b"TEX1..body\0Nswap_Wave\0last\0Nswap_a\0Nswap_");
    assert_eq!(names, ["Wave.bti", "a.bti"]);
}

/// The made-up material's second texture is read by an indirect stage. Here it and the first are CMPR.
#[test]
fn textures_of_offsets_are_never_compressed() {
    let mut file = build(&mixed(attribute_sets()[1].1.clone(), 5));
    let tex = (0..file.len())
        .find(|i| file[*i..].starts_with(b"TEX1"))
        .unwrap();
    let first = tex + be(&file, tex + 0xC, 4);
    for i in 0..2 {
        file[first + i * 32] = 14;
        // One color for each block, the first one larger: no holes.
        let image = first + i * 32 + be(&file, first + i * 32 + 0x1C, 4);
        file[image..image + 128].fill(0);
        file[image] = 0xF0;
    }
    let m = model::convert("x", &file).unwrap();
    let tex = block(&m.main, b"TEX1").unwrap();
    let first = le(tex, 0xC, 4);
    let format = |i: usize| {
        let at = first + i * 32 + le(tex, first + i * 32 + 0x1C, 4);
        Record::parse(&tex[at..]).unwrap().format
    };
    assert_eq!(format(0), NvFormat::Dxt1);
    assert!(format(1).holds_offsets());
}

/// The made-up material bends by its map 1. Its one TEV stage reads that map too, or another, or none.
#[test]
fn textures_that_bend_and_are_drawn_are_marked() {
    let uses = |map: u8, stages: u8| {
        let mut file = build(&mixed(attribute_sets()[1].1.clone(), 5));
        let mat = (0..file.len())
            .find(|i| file[*i..].starts_with(b"MAT3"))
            .unwrap();
        let (inputs, count) = (be(&file, mat + 0x4C, 4), be(&file, mat + 0x58, 4));
        file[mat + inputs + 1] = map;
        file[mat + count] = stages;
        let m = model::convert("x", &file).unwrap();
        let tex = block(&m.main, b"TEX1").unwrap();
        let first = le(tex, 0xC, 4);
        [0, 1].map(|i| {
            let at = first + i * 32 + le(tex, first + i * 32 + 0x1C, 4);
            let flags = Record::parse(&tex[at..]).unwrap().flags;
            flags & (record::OFFSETS | record::BOTH | record::ONE_WAY)
        })
    };
    let bends = record::OFFSETS | record::ONE_WAY;
    assert_eq!(uses(1, 1), [0, record::BOTH]);
    assert_eq!(uses(0, 1), [0, bends]);
    assert_eq!(uses(0xFF, 1), [0, bends]);
    assert_eq!(uses(1, 0), [0, bends]);
}

/// The game's own code writes to normal maps, which it knows by their names, as the fourth texture's. So archives never share those.
#[test]
fn normal_maps_are_not_shared() {
    let m = model::convert("x", &build(&mixed(attribute_sets()[1].1.clone(), 5))).unwrap();
    let tex = block(&m.main, b"TEX1").unwrap();
    let flags = [1, 3].map(|i| {
        let at = le(tex, 0xC, 4) + i * 32;
        let record = Record::parse(&tex[at + le(tex, at + 0x1C, 4)..]).unwrap();
        record.flags & (record::OFFSETS | record::ONE_WAY)
    });
    assert_eq!(flags, [record::OFFSETS | record::ONE_WAY, record::OFFSETS]);
}

/// One track: these textures of the model, on this map of this material.
pub(crate) fn texture_animation(material: &str, map: u8, textures: &[u16]) -> Vec<u8> {
    let mut b = BlockMaker::new(b"TPT1", 0x20);
    b.set(0xC, 2, 1);
    b.table(0x10, &[0, textures.len() as u8, 0, 1, map, 0xFF, 0, 0]);
    let list: Vec<u16> = [&[99], textures].concat();
    b.table(
        0x14,
        &list
            .iter()
            .flat_map(|t| t.to_be_bytes())
            .collect::<Vec<_>>(),
    );
    b.table(0x18, &[0, 0]);
    b.table(0x1C, &name_table(&[material]));
    file(b"J3D1btp1", &[b.finish()])
}

/// A model with one material, its name, and the map that its indirect stage reads.
pub(crate) fn bending_model() -> (Vec<u8>, String, u8) {
    let model = build(&mixed(attribute_sets()[1].1.clone(), 5));
    let materials = pattern::materials(&model).unwrap();
    let [(material, maps)] = &materials[..] else {
        panic!("{materials:?}");
    };
    let material = String::from_utf8(material.clone()).unwrap();
    (model, material, maps[0])
}

/// An animation in the same archive puts a texture on the map that the indirect stage reads.
#[test]
fn animated_offsets_are_marked() {
    use crate::conv::rarc::tests::{rarc, Node::File};
    use crate::conv::yaz0::tests::compress_yaz0;
    let (model, material, map) = bending_model();
    let material = &material[..];
    let marked_in = |model: Vec<u8>, animation: Vec<u8>| {
        let source = rarc(&[File(b"a.bdl", model), File(b"a.btp", animation)]);
        let mut out = Vec::new();
        convert(&Input::new("a.arc", &source), &mut |o| {
            out.push(o);
            Ok(())
        })
        .unwrap();
        let model = out.iter().find(|o| o.path.ends_with("a.bdl")).unwrap();
        let tex = block(&model.data, b"TEX1").unwrap();
        let first = le(tex, 0xC, 4);
        let is_marked = |i: usize| {
            let at = first + i * 32 + le(tex, first + i * 32 + 0x1C, 4);
            Record::parse(&tex[at..]).unwrap().flags & record::OFFSETS != 0
        };
        [0, 1, 2, 3].map(is_marked)
    };
    let marked = |animation: Vec<u8>| marked_in(model.clone(), animation);
    // The second one by the material itself, the fourth by its name. The third is the first under another name.
    let still = [false, true, false, true];
    assert_eq!(marked(texture_animation(material, map + 1, &[0])), still);
    assert_eq!(marked(texture_animation("another", map, &[0])), still);
    assert_eq!(marked(texture_animation(material, map, &[1])), still);
    assert_eq!(
        marked(texture_animation(material, map, &[1, 0])),
        [true, true, false, true]
    );
    // Each compressed by itself, which an archive allows
    let packed = compress_yaz0(&texture_animation(material, map, &[1, 0]));
    assert_eq!(
        marked_in(compress_yaz0(&model), packed),
        [true, true, false, true]
    );

    let track = pattern::patterns(&texture_animation("m", 3, &[7, 5, 7])).unwrap();
    let want = Pattern {
        material: b"m".to_vec(),
        map: 3,
        textures: vec![5, 7],
    };
    assert_eq!(track, [want]);
    // Damage is the converters' to report. This only must not fall over it.
    for file in [texture_animation(material, map, &[1, 0]), model.clone()] {
        for at in (0x20..file.len().min(0x4000)).step_by(3) {
            let mut bad = file.clone();
            bad[at] = 0xFF;
            let _ = (pattern::patterns(&bad), pattern::materials(&bad));
            let _ = (
                pattern::patterns(&file[..at]),
                pattern::materials(&file[..at]),
            );
        }
    }
}

#[test]
fn a_material_table_has_no_mesh() {
    let full = build(&mixed(attribute_sets()[1].1.clone(), 5));
    let blocks = [b"MAT3", b"TEX1"].map(|t| source_block(&full, t).to_vec());
    let m = model::convert("x", &file(b"J3D2bmt3", &blocks)).unwrap();
    assert!(m.vertices.is_empty() && m.commands.is_empty() && !m.pixels.is_empty());
    let whole = model::convert("x", &full).unwrap();
    for tag in [b"MAT3", b"TEX1"] {
        assert_eq!(block(&m.main, tag), block(&whole.main, tag));
    }
    let e = model::convert("x", &file(b"J3D2bdl4", &blocks)).unwrap_err();
    assert!(e.contains("INF1"), "{e}");
}

#[test]
fn converters_emit_the_parts() {
    let run = |path: &str, data: &[u8]| {
        let mut out: Vec<Output> = Vec::new();
        convert(&Input::new(path, data), &mut |o| {
            out.push(o);
            Ok(())
        })
        .unwrap();
        out.into_iter()
            .map(|o| (o.path, o.kind, o.flags))
            .collect::<Vec<_>>()
    };
    let file = build(&mixed(attribute_sets()[1].1.clone(), 5));
    let part = |p: &str| format!("a/b.bdl/{p}");
    assert_eq!(
        run("a/b.bdl", &file),
        [
            ("a/b.bdl".to_string(), Kind::MODEL, 0),
            (part("vertices"), Kind::MODEL, FLAG_GPU),
            (part("commands"), Kind::MODEL, FLAG_GPU),
            (part("pixels"), Kind::TEXTURE, FLAG_GPU),
        ]
    );
    let bck = animation(b"bck1");
    assert_eq!(
        run("a.bck", &bck),
        [("a.bck".to_string(), Kind::ANIMATION, 0)]
    );
    assert_eq!(
        run("a.bas", &sounds()),
        [("a.bas".to_string(), Kind::ANIMATION, 0)]
    );
}

// Animations

/// Made-up tracks, and how many values of a pool they use.
struct Tracks {
    table: Vec<u8>,
    used: usize,
}

/// `count` tracks. Every fourth is empty, every fourth has one key.
fn tracks(count: usize, keys: bool, extra: usize) -> Tracks {
    let (mut table, mut used) = (Vec::new(), 0usize);
    for i in 0..count {
        let n = [3usize, 1, 0, 2][i % 4];
        let two = i % 3 == 0;
        let first = if n == 0 { 0 } else { used };
        table.extend((n as u16).to_be_bytes());
        table.extend((first as u16).to_be_bytes());
        if keys {
            table.extend(u16::from(two).to_be_bytes());
        }
        used += match n {
            0 | 1 => n,
            _ if !keys => n,
            _ => n * if two { 4 } else { 3 },
        };
        table.extend(vec![1; extra]);
    }
    Tracks { table, used }
}

fn numbers(size: usize, count: usize) -> Vec<u8> {
    let one = |i: usize| ((i as u32 + 1) * 0x0102_0305).to_be_bytes()[4 - size..].to_vec();
    (0..count).flat_map(one).collect()
}

/// A made-up file of the given type.
fn animation(kind: &[u8; 4]) -> Vec<u8> {
    let whole = |tag: &[u8; 4], header: usize| BlockMaker::new(tag, header);
    let names = name_table(&["one", "two"]);
    let b = match kind {
        b"bck1" | b"bca1" => {
            let keys = kind == b"bck1";
            let mut b = whole(if keys { b"ANK1" } else { b"ANF1" }, 0x24);
            b.set(0xC, 2, 2);
            let t = tracks(18, keys, 0);
            b.table(0x14, &t.table);
            b.table(0x18, &numbers(4, t.used + 3));
            b.table(0x1C, &numbers(2, t.used + 3));
            b.table(0x20, &numbers(4, t.used + 3));
            b
        }
        b"btk1" => {
            let mut b = whole(b"TTK1", 0x60);
            for (count, at, pools) in [(0xC, 0x14, 0x28), (0x34, 0x3C, 0x50)] {
                b.set(count, 2, 6);
                let t = tracks(18, true, 0);
                b.table(at, &t.table);
                b.table(at + 4, &numbers(2, 2));
                b.table(at + 8, &names);
                b.table(at + 12, &[0, 1]);
                b.table(at + 16, &numbers(4, 6));
                b.table(pools, &numbers(4, t.used));
                b.table(pools + 4, &numbers(2, t.used));
                b.table(pools + 8, &numbers(4, t.used));
            }
            b
        }
        b"bpk1" | b"bpa1" => {
            let keys = kind == b"bpk1";
            let mut b = whole(if keys { b"PAK1" } else { b"PAF1" }, 0x34);
            b.set(0xE, 2, 2);
            let t = tracks(8, keys, 0);
            b.table(0x18, &t.table);
            b.table(0x1C, &numbers(2, 2));
            b.table(0x20, &names);
            for i in 0..4 {
                b.table(0x24 + i * 4, &numbers(if keys { 2 } else { 1 }, t.used + 1));
            }
            b
        }
        b"brk1" => {
            let mut b = whole(b"TRK1", 0x58);
            for (count, table, ids, name, pools) in
                [(0xC, 0x20, 0x28, 0x30, 0x38), (0xE, 0x24, 0x2C, 0x34, 0x48)]
            {
                b.set(count, 2, 2);
                let mut t = tracks(8, true, 0);
                t.table.splice(24..24, [1, 0xFF, 0xFF, 0xFF]);
                t.table.extend([2, 0xFF, 0xFF, 0xFF]);
                b.table(table, &t.table);
                b.table(ids, &numbers(2, 2));
                b.table(name, &names);
                for i in 0..4 {
                    b.table(pools + i * 4, &numbers(2, t.used));
                }
            }
            b
        }
        b"btp1" => {
            let mut b = whole(b"TPT1", 0x20);
            b.set(0xC, 2, 2);
            let t = tracks(2, false, 4);
            b.table(0x10, &t.table);
            b.table(0x14, &numbers(2, t.used));
            b.table(0x18, &numbers(2, 2));
            b.table(0x1C, &names);
            b
        }
        b"bva1" => {
            let mut b = whole(b"VAF1", 0x18);
            b.set(0xC, 2, 3);
            let t = tracks(3, false, 0);
            b.table(0x10, &t.table);
            b.table(0x14, &numbers(1, t.used + 1));
            b
        }
        b"blk1" | b"bla1" => {
            let keys = kind == b"blk1";
            let mut b = whole(if keys { b"CLK1" } else { b"CLF1" }, 0x18);
            b.set(0xC, 2, 3);
            let t = tracks(3, keys, 0);
            b.table(0x10, &t.table);
            b.table(0x14, &numbers(4, t.used + 1));
            b
        }
        _ => {
            let keys = kind == b"bxk1";
            let mut b = whole(if keys { b"VCK1" } else { b"VCF1" }, 0x40);
            let t = tracks(8, keys, 0);
            for i in 0..2 {
                b.set(0xC + i * 2, 2, 2);
                b.table(0x18 + i * 4, &t.table);
                b.table(
                    0x20 + i * 4,
                    &[0, 2, 0xFF, 0xFF, 0, 0, 0, 0, 0, 1, 0xFF, 0xFF, 0, 0, 0, 2],
                );
                b.table(0x28 + i * 4, &numbers(2, 3));
            }
            for i in 0..4 {
                b.table(0x30 + i * 4, &numbers(if keys { 2 } else { 1 }, t.used + 1));
            }
            b
        }
    };
    let mut b = b;
    b.set(8, 1, 2);
    b.set(9, 1, 0xFF);
    b.set(
        0xA,
        if matches!(kind, b"bpk1" | b"bpa1") {
            1
        } else {
            2
        },
        77,
    );
    let mut header = *b"J3D1????";
    header[4..].copy_from_slice(kind);
    file(&header, &[b.finish()])
}

const KINDS: [&[u8; 4]; 12] = [
    b"bck1", b"bca1", b"btk1", b"brk1", b"bpk1", b"bpa1", b"btp1", b"bva1", b"blk1", b"bla1",
    b"bxk1", b"bxa1",
];

fn sounds() -> Vec<u8> {
    let mut out = vec![0, 2, 0, 0, 0, 0, 0, 0];
    for i in 0..2u8 {
        out.extend([0, 1, 0, i]);
        out.extend(12.5f32.to_be_bytes());
        out.extend([0x3F, 0x80, 0, 0, 0, 0, 0, 0]);
        out.extend([0, 0, 1, 2]);
        out.extend([1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 0, 9]);
    }
    out
}

#[test]
fn animations_are_swapped_in_place() {
    for kind in KINDS {
        let name = String::from_utf8_lossy(kind).into_owned();
        let source = animation(kind);
        let got = anim::convert(&source).unwrap_or_else(|e| panic!("{name}: {e}"));
        assert_eq!(got.len(), source.len(), "{name}");
        assert!(got.starts_with(b"1D3J"));
        assert_eq!(le(&got, 4, 4), be(&source, 4, 4), "{name}");
        let (a, b) = (&source[32..], &got[32..]);
        same(a, b, 0, 4, 2);
        same(a, b, 8, 1, 2);
    }
    let pools = |kind: &[u8; 4], list: &[(usize, usize, usize)]| {
        let source = animation(kind);
        let got = anim::convert(&source).unwrap();
        for (field, size, count) in list {
            let (a, b) = (&source[32..], &got[32..]);
            assert_eq!(be(a, *field, 4), le(b, *field, 4));
            same(a, b, be(a, *field, 4), *size, *count);
        }
    };
    let used = |n, keys| tracks(n, keys, 0).used;
    // Table first. Of the pools at least what the last track of their type has.
    pools(
        b"bck1",
        &[(0x14, 2, 54), (0x18, 4, 40), (0x1C, 2, 40), (0x20, 4, 30)],
    );
    pools(
        b"bca1",
        &[(0x14, 2, 36), (0x18, 4, used(16, false)), (0x1C, 2, 20)],
    );
    pools(
        b"btk1",
        &[
            (0x14, 2, 54),
            (0x18, 2, 2),
            (0x20, 1, 2),
            (0x24, 4, 6),
            (0x28, 4, 20),
            (0x50, 4, 20),
        ],
    );
    pools(
        b"brk1",
        &[
            (0x20, 2, 12),
            (0x28, 2, 2),
            (0x2C, 2, 2),
            (0x38, 2, 9),
            (0x48, 2, 9),
        ],
    );
    pools(b"bpk1", &[(0x18, 2, 24), (0x1C, 2, 2), (0x24, 2, 9)]);
    pools(b"bpa1", &[(0x18, 2, 16), (0x1C, 2, 2), (0x24, 1, 3)]);
    pools(b"btp1", &[(0x14, 2, 4), (0x18, 2, 2)]);
    pools(b"bva1", &[(0x10, 2, 6), (0x14, 1, 4)]);
    pools(b"blk1", &[(0x10, 2, 9), (0x14, 4, 13)]);
    pools(b"bla1", &[(0x10, 2, 6), (0x14, 4, 4)]);
    pools(
        b"bxk1",
        &[(0x18, 2, 24), (0x28, 2, 3), (0x2C, 2, 3), (0x30, 2, 9)],
    );
    pools(b"bxa1", &[(0x18, 2, 16), (0x28, 2, 3), (0x30, 1, 3)]);
}

#[test]
fn sound_tables_are_swapped() {
    let mut source = sounds();
    let got = anim::convert_sounds(&source).unwrap();
    same(&source, &got, 0, 2, 2);
    for i in 0..2 {
        same(&source, &got, 8 + i * 32, 4, 5);
        same(&source, &got, 8 + i * 32 + 20, 1, 8);
    }
    source[1] = 3;
    assert!(anim::convert_sounds(&source).is_err());
}

#[test]
fn an_animation_with_the_wrong_block_is_refused() {
    let mut bad = animation(b"bck1");
    bad[4..8].copy_from_slice(b"brk1");
    assert!(anim::convert(&bad).is_err());
    bad[4..8].copy_from_slice(b"bzz1");
    assert!(!anim::is_animation(&bad));
}

// Damage

/// A model of a few hundred bytes a block, so that every byte can be tried.
fn small() -> Vec<u8> {
    let mut s = spec(vec![
        attribute(9, INDEX8, 1, S16, 4, 90.0),
        attribute(10, INDEX8, 0, S16, 14, 1.0),
        attribute(13, INDEX16, 1, F32, 0, 1.0),
    ]);
    (s.elements, s.joints, s.envelopes) = (6, 3, 2);
    let mut r = Random(9);
    s.shapes = vec![
        random_shape(&mut r, 6, 5, 3, true),
        random_shape(&mut r, 6, 5, 0, false),
    ];
    s.shapes.iter_mut().for_each(|s| s.groups.truncate(2));
    build(&s)
}

/// Any outcome is fine except a panic. `convert` itself refuses meshes that `check` doesn't like.
#[test]
fn damaged_models_never_panic() {
    let file = small();
    model::convert("x", &file).unwrap();
    let end = file.len() - source_block(&file, b"TEX1").len();
    for cut in (0..file.len()).step_by(3) {
        assert!(
            cut + 32 > file.len() || model::convert("x", &file[..cut]).is_err(),
            "{cut}"
        );
    }
    let mut accepted = 0;
    for at in 0..end + 0x120 {
        for value in [0, 1, 0x7F, 0xFF, file[at] ^ 0x10] {
            let mut bad = file.clone();
            bad[at] = value;
            accepted += u32::from(model::convert("x", &bad).is_ok());
        }
    }
    let mut r = Random(77);
    for _ in 0..4000 {
        let mut bad = file.clone();
        for _ in 0..1 + r.next(6) {
            bad[r.next(end as u32) as usize] = r.next(256) as u8;
        }
        accepted += u32::from(model::convert("x", &bad).is_ok());
    }
    assert!(accepted > 1000, "{accepted}");
}

#[test]
fn damaged_animations_never_panic() {
    for kind in KINDS {
        let file = animation(kind);
        for cut in 0..file.len() {
            let _ = anim::convert(&file[..cut]);
        }
        for at in 0..file.len() {
            for value in [0, 1, 2, 0x7F, 0x80, 0xFF] {
                let mut bad = file.clone();
                bad[at] = value;
                let _ = anim::convert(&bad);
            }
        }
    }
    let file = sounds();
    for cut in 0..file.len() {
        assert!(anim::convert_sounds(&file[..cut]).is_err());
    }
}

/// The checker itself: whatever byte is changed, it says yes or no.
#[test]
fn damaged_meshes_are_checked_without_a_panic() {
    let good = mesh_of(&model::convert("x", &small()).unwrap());
    check(&good).unwrap();
    let mut refused = 0;
    for section in 0..3 {
        let part = |m: &mut Mesh| match section {
            0 => std::mem::take(&mut m.cpu),
            1 => std::mem::take(&mut m.gpu),
            _ => std::mem::take(&mut m.cmd),
        };
        let bytes = part(&mut good.clone());
        for at in 0..bytes.len() {
            for value in [0, 1, 0x7F, 0xFF] {
                let mut bad = good.clone();
                let mut b = bytes.clone();
                b[at] = value;
                match section {
                    0 => bad.cpu = b,
                    1 => bad.gpu = b,
                    _ => bad.cmd = b,
                }
                refused += u32::from(check(&bad).is_err());
            }
        }
    }
    assert!(refused > 500, "{refused}");
}

/// The same bytes on every machine. If this changes on purpose, so do all packs.
#[test]
fn output_is_the_same_everywhere() {
    let mut all = Vec::new();
    for (_, set) in attribute_sets() {
        let m = model::convert("x", &build(&mixed(set, 11))).unwrap();
        for part in [&m.main, &m.vertices, &m.commands, &m.pixels] {
            all.extend(sha1(part));
        }
    }
    for kind in KINDS {
        all.extend(sha1(&anim::convert(&animation(kind)).unwrap()));
    }
    assert_eq!(hex(&sha1(&all)), GOLDEN);
}
const GOLDEN: &str = "dd71b102d68def4ebe7b200a3bfcba812cbe4730";

/// For `tests/mesh/test_model.py`, which checks the same files with the console's own header.
#[test]
fn write_samples() {
    let Some(folder) = std::env::var_os("GXB_MODEL_SAMPLES") else {
        return;
    };
    let folder = std::path::PathBuf::from(folder);
    for (i, (_, set)) in attribute_sets().into_iter().enumerate() {
        for seed in 1..6 {
            let mut s = mixed(set.clone(), seed);
            if set[0].access != DIRECT && seed == 2 {
                s.material = "Fur";
            }
            let file = build(&s);
            let mesh = mesh_of(&model::convert("x", &file).unwrap());
            let mut expected = Vec::new();
            for shape in decode_source(&file) {
                expected.extend((shape.len() as u32).to_le_bytes());
                for c in shape.iter().flatten() {
                    expected.extend(u32::from(c.matrix).to_le_bytes());
                    let normals = c.normals.iter().flatten();
                    for v in c
                        .position
                        .iter()
                        .chain(normals)
                        .chain(c.tex.iter().flatten())
                    {
                        expected.extend(v.to_le_bytes());
                    }
                    expected.extend(c.colors.iter().flatten());
                }
            }
            for (part, data) in [
                ("cpu", &mesh.cpu),
                ("gpu", &mesh.gpu),
                ("cmd", &mesh.cmd),
                ("tri", &expected),
            ] {
                std::fs::write(folder.join(format!("{i}-{seed}.{part}")), data).unwrap();
            }
        }
    }
}
