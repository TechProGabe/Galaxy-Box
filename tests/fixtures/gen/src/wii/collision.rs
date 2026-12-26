//! Collision (KCL) and the attributes of its triangles (`.pa`).

use super::Big;

/// A square floor at `height`, up to `size`, and `size` along each half side, whose one octree cell lists both triangles.
pub fn floor(size: f32, height: f32) -> Vec<u8> {
    // Cells of twice the needed size: a power of two that holds the floor and what stands on it.
    let cell = (size as u32 * 4).next_power_of_two();
    let half = cell as f32 / 2.0;
    let mut b = Big::new();
    let head = 0x38;
    let normals = head + 2 * 12;
    let triangles = normals + 7 * 12;
    let tree = triangles + 2 * 16;
    // The table counts from 1, so it starts one triangle before its first.
    b.u32s(&[head, normals, triangles - 16, tree]);
    b.f32s(&[40.0, -half, -half, -half]);
    b.u32s(&[!(cell - 1); 3]);
    b.u32s(&[cell.trailing_zeros(), u32::MAX, u32::MAX]);
    // The two corners away from the diagonal.
    b.f32s(&[-size, height, -size, size, height, size]);
    // Up; then for each triangle the ways out through the two edges at its corner and through the diagonal.
    let d = std::f32::consts::FRAC_1_SQRT_2;
    b.f32s(&[0., 1., 0.]);
    b.f32s(&[0., 0., -1., -1., 0., 0., d, 0., d]);
    b.f32s(&[0., 0., 1., 1., 0., 0., -d, 0., -d]);
    // How far the diagonal is from the corner, corner, face, three edges, row in the attributes.
    let far = size * std::f32::consts::SQRT_2;
    b.f32s(&[far]).u16s(&[0, 0, 1, 2, 3, 0]);
    b.f32s(&[far]).u16s(&[1, 0, 4, 5, 6, 1]);
    assert_eq!(b.len() as u32, tree);
    // One leaf, whose offset is that of the two bytes before its list.
    b.u32(1 << 31 | 2).u16s(&[1, 2, 0]).align(4);
    b.0
}
