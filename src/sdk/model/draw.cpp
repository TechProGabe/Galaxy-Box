// SPDX-License-Identifier: GPL-3.0-only
#include "sdk/gx/backend.h"  // first: its integer types have to come before Petari's

#include "gxb/mem.h"
#include "gxb/model.h"

namespace gxb::model {

void draw(const GxbMesh* mesh, unsigned shape_number, unsigned batch_number, unsigned texture_indices) {
    const GxbMeshShape& shape = gxb_mesh_shapes(mesh)[shape_number];
    const GxbMeshBatch& batch = gxb_mesh_batches(mesh)[batch_number];
    gx::Mesh m;
    m.layout = &gxb_mesh_layouts(mesh)[shape.layout];
    m.gx_attrs = shape.gx_attrs | texture_indices << 1;  // GX_VA_TEX0MTXIDX is bit 1
    m.gpu = mesh->rt_gpu_base + shape.vtx_off;
    m.slots = static_cast<uint16_t>(shape.gx_attrs & GXB_GX_PNMTXIDX ? (1u << batch.palette_count) - 1 : 1);
    m.words = static_cast<const uint32_t*>(gxb_gpu_cached(mesh->rt_cmd_base + batch.cmd_off));
    m.nwords = gxb_mesh_cmd_words(batch.index_count);
    m.words_gpu = mesh->rt_cmd_base + batch.cmd_off;
    if (shape.cull_radius >= 0) m.center = shape.cull_center, m.radius = shape.cull_radius;
    gx::gx_draw_mesh(m);
}

void load_slot(unsigned slot, const float (*position)[4], const float (*normal)[3]) { gx::gx_load_slot(slot, position, normal); }

}  // namespace gxb::model
