#!/usr/bin/env python3
"""Writes methods.inc, the NV2A methods the renderer may send and the values each may have.

  make_methods.py path/to/nv2a_regs.h

Offsets, field masks and values come from xemu's hw/xbox/nv2a/nv2a_regs.h at the commit below (LGPL 2 or later; the
notice goes into methods.inc). How many words a method has, and what kind of value it takes, is written down here from
envytools' nv20_3d.xml (MIT, commit f102b823) and from how xemu's pgraph reads it. Not a source for anything the
console does: only for what a word means. SPDX-License-Identifier: GPL-3.0-or-later
"""
import os
import re
import sys

COMMIT = "ed6d2262827e7725e4471f71c29119361b3a96c4"
HERE = os.path.dirname(os.path.abspath(__file__))

# name, words, stride if not 4, kind. Kinds:
#   any    every value is right          bool   0 or 1               float  finite
#   eight  a float from -8 up to 8, without 8
#   zero   only 0                         enum   one of the header's NAME_V_*, or the values given
#   bits   the fields given, masks from the header; a field with values in the header must have one of them
#   mask   nothing outside the number given
# Not in xemu's header. In envytools and in nxdk's nv_regs.h: the line's width in eighths of a pixel, 9 bits; and the
# order to forget fetched vertices.
MISSING = {"SET_LINE_WIDTH": 0x0380, "BREAK_VERTEX_BUFFER_CACHE": 0x1710,
           **{"SET_TEXTURE_SET_BUMP_ENV_MAT_%d" % i: 0x1B68 + i * 4 for i in range(4)}}     # of units 1 to 3
GL_COMPARE = list(range(0x200, 0x208))
# zero, keep, replace, up and down to the ends, invert, up and down around: the header has them once, under NV097_SET_STENCIL_OP
STENCIL_OPS = [0, 0x1E00, 0x1E01, 0x1E02, 0x1E03, 0x150A, 0x8507, 0x8508]
METHODS = [
    ("NO_OPERATION", 1, "any"), ("WAIT_FOR_IDLE", 1, "zero"),
    ("SET_SURFACE_CLIP_HORIZONTAL", 1, "any"), ("SET_SURFACE_CLIP_VERTICAL", 1, "any"),
    ("SET_SURFACE_FORMAT", 1, "bits", "COLOR ZETA TYPE ANTI_ALIASING WIDTH HEIGHT"),
    ("SET_SURFACE_PITCH", 1, "mask", 0xFFC0FFC0), ("SET_SURFACE_COLOR_OFFSET", 1, "mask", 0x07FFFFC0), ("SET_SURFACE_ZETA_OFFSET", 1, "mask", 0x07FFFFC0),
    ("SET_COMBINER_ALPHA_ICW", 8, "any"), ("SET_COMBINER_SPECULAR_FOG_CW0", 1, "any"), ("SET_COMBINER_SPECULAR_FOG_CW1", 1, "any"),
    # bit 20, perspective for textures, isn't in xemu's header: NV_097_SET_CONTROL0_TEXTUREPERSPECTIVE in RXDK's Direct3D
    ("SET_CONTROL0", 1, "mask", 0x00111001),
    ("SET_LIGHT_CONTROL", 1, "mask", 0x00030001), ("SET_FOG_MODE", 1, "enum"), ("SET_FOG_GEN_MODE", 1, "enum"), ("SET_FOG_ENABLE", 1, "bool"),
    ("SET_FOG_COLOR", 1, "any"), ("SET_WINDOW_CLIP_TYPE", 1, "bool"),
    ("SET_WINDOW_CLIP_HORIZONTAL", 8, "mask", 0x0FFF0FFF), ("SET_WINDOW_CLIP_VERTICAL", 8, "mask", 0x0FFF0FFF),
    ("SET_ALPHA_TEST_ENABLE", 1, "bool"), ("SET_BLEND_ENABLE", 1, "bool"), ("SET_CULL_FACE_ENABLE", 1, "bool"),
    ("SET_DEPTH_TEST_ENABLE", 1, "bool"), ("SET_DITHER_ENABLE", 1, "bool"), ("SET_LIGHTING_ENABLE", 1, "bool"),
    ("SET_POINT_PARAMS_ENABLE", 1, "bool"), ("SET_SKIN_MODE", 1, "mask", 7), ("SET_STENCIL_TEST_ENABLE", 1, "bool"),
    ("SET_ALPHA_FUNC", 1, "enum", GL_COMPARE), ("SET_ALPHA_REF", 1, "mask", 0xFF),
    ("SET_BLEND_FUNC_SFACTOR", 1, "enum"), ("SET_BLEND_FUNC_DFACTOR", 1, "enum"), ("SET_BLEND_EQUATION", 1, "enum"),
    ("SET_BLEND_COLOR", 1, "any"), ("SET_STENCIL_MASK", 1, "mask", 0xFF), ("SET_STENCIL_FUNC", 1, "enum", GL_COMPARE),
    ("SET_STENCIL_FUNC_REF", 1, "mask", 0xFF), ("SET_STENCIL_FUNC_MASK", 1, "mask", 0xFF),
    ("SET_STENCIL_OP_FAIL", 1, "enum", STENCIL_OPS), ("SET_STENCIL_OP_ZFAIL", 1, "enum", STENCIL_OPS), ("SET_STENCIL_OP_ZPASS", 1, "enum", STENCIL_OPS),
    ("SET_DEPTH_FUNC", 1, "enum", GL_COMPARE), ("SET_COLOR_MASK", 1, "mask", 0x01010101), ("SET_DEPTH_MASK", 1, "bool"),
    ("SET_SHADE_MODE", 1, "enum"), ("SET_LINE_WIDTH", 1, "mask", 0x1FF), ("SET_CLIP_MIN", 1, "float"), ("SET_CLIP_MAX", 1, "float"),
    ("SET_CULL_FACE", 1, "enum"), ("SET_FRONT_FACE", 1, "enum"), ("SET_SPECULAR_ENABLE", 1, "bool"), ("SET_POINT_SIZE", 1, "mask", 0x1FF),
    ("SET_FOG_PARAMS", 3, "float"), ("SET_COMBINER_FACTOR0", 8, "any"), ("SET_COMBINER_FACTOR1", 8, "any"),
    ("SET_COMBINER_ALPHA_OCW", 8, "mask", 0x0003FFFF), ("SET_COMBINER_COLOR_ICW", 8, "any"),
    ("SET_TRANSFORM_PROGRAM", 32, "any"), ("SET_TRANSFORM_CONSTANT", 32, "float"),
    ("BREAK_VERTEX_BUFFER_CACHE", 1, "zero"),
    ("SET_VERTEX_DATA_ARRAY_OFFSET", 16, "mask", 0x07FFFFFF), ("SET_VERTEX_DATA_ARRAY_FORMAT", 16, "bits", "TYPE SIZE STRIDE"),
    ("SET_LOGIC_OP_ENABLE", 1, "bool"), ("SET_LOGIC_OP", 1, "enum", list(range(0x1500, 0x1510))),
    ("CLEAR_REPORT_VALUE", 1, "mask", 1), ("SET_ZPASS_PIXEL_COUNT_ENABLE", 1, "bool"), ("GET_REPORT", 1, "mask", 0x01FFFFF0),
    ("SET_BEGIN_END", 1, "mask", 0xF), ("ARRAY_ELEMENT16", 1, "any"), ("ARRAY_ELEMENT32", 1, "any"), ("DRAW_ARRAYS", 1, "any"),
    ("SET_VERTEX_DATA4F_M", 64, "float"),
    # RXDK d3d8.h: D3DTEXTURE_ALIGNMENT 128, D3DTEXTURE_PITCH_ALIGNMENT 64, D3D_RENDER_MEMORY_ALIGNMENT 64. The console refused a
    # texture on a multiple of 64 with a data error (G17)
    ("SET_TEXTURE_OFFSET", 4, "mask", 0x07FFFF80, 64),
    ("SET_TEXTURE_FORMAT", 4, "bits", "CONTEXT_DMA CUBEMAP_ENABLE BORDER_SOURCE DIMENSIONALITY COLOR MIPMAP_LEVELS BASE_SIZE_U BASE_SIZE_V BASE_SIZE_P", 64),
    ("SET_TEXTURE_ADDRESS", 4, "mask", 0x00070707, 64),
    ("SET_TEXTURE_CONTROL0", 4, "bits", "ENABLE MIN_LOD_CLAMP MAX_LOD_CLAMP", 64),
    ("SET_TEXTURE_CONTROL1", 4, "mask", 0xFFC00000, 64),
    ("SET_TEXTURE_FILTER", 4, "mask", 0xFF07FFFF, 64),
    ("SET_TEXTURE_IMAGE_RECT", 4, "any", None, 64),
    # 256 colors by DMA channel A: bits 2 and 3 are the length, bit 0 the channel
    ("SET_TEXTURE_PALETTE", 4, "mask", 0x03FFFFC0, 64),
    # -8 to 8 without 8: D3DTSS_BUMPENVMAT00 and so on in Microsoft's D3D9 reference. The console refused 12.65 with a data error (G17)
    ("SET_TEXTURE_SET_BUMP_ENV_MAT_0", 3, "eight", None, 64), ("SET_TEXTURE_SET_BUMP_ENV_MAT_1", 3, "eight", None, 64),
    ("SET_TEXTURE_SET_BUMP_ENV_MAT_2", 3, "eight", None, 64), ("SET_TEXTURE_SET_BUMP_ENV_MAT_3", 3, "eight", None, 64),
    ("BACK_END_WRITE_SEMAPHORE_RELEASE", 1, "any"), ("SET_ZMIN_MAX_CONTROL", 1, "bits", "ZCLAMP_EN"),
    ("SET_ZSTENCIL_CLEAR_VALUE", 1, "any"), ("SET_COLOR_CLEAR_VALUE", 1, "any"), ("CLEAR_SURFACE", 1, "mask", 0xF3),
    ("SET_CLEAR_RECT_HORIZONTAL", 1, "mask", 0x0FFF0FFF), ("SET_CLEAR_RECT_VERTICAL", 1, "mask", 0x0FFF0FFF),
    ("SET_SPECULAR_FOG_FACTOR", 2, "any"), ("SET_COMBINER_COLOR_OCW", 8, "mask", 0x000FFFFF), ("SET_COMBINER_CONTROL", 1, "mask", 0x0001110F),
    ("SET_SHADER_STAGE_PROGRAM", 1, "mask", 0x000FFFFF), ("SET_DOT_RGBMAPPING", 1, "mask", 0x777), ("SET_SHADER_OTHER_STAGE_INPUT", 1, "mask", 0x00330000 | 0x3),
    ("SET_TRANSFORM_EXECUTION_MODE", 1, "bits", "MODE RANGE_MODE"), ("SET_TRANSFORM_PROGRAM_CXT_WRITE_EN", 1, "bool"),
    ("SET_TRANSFORM_PROGRAM_LOAD", 1, "mask", 0xFF), ("SET_TRANSFORM_PROGRAM_START", 1, "mask", 0xFF), ("SET_TRANSFORM_CONSTANT_LOAD", 1, "mask", 0xFF),
    ("FLIP_INCREMENT_WRITE", 1, "zero"), ("FLIP_STALL", 1, "zero"),
]


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(sys.argv[1], encoding="utf-8") as f:
        text = f.read()
    notice = text[text.index("/*"):text.index("*/")]
    found = dict(MISSING)
    for name, value in re.findall(r"^\s*#\s*define\s+NV097_(\w+)\s+(\([^)\n]*\)|0[xX][0-9A-Fa-f]+|\d+)", text, re.M):
        shift = re.match(r"\((\d+) << (\d+)\)", value)
        found[name] = int(shift.group(1)) << int(shift.group(2)) if shift else int(value, 0)
    out = [notice.rstrip() + "\n *\n * Made by make_methods.py from xemu's hw/xbox/nv2a/nv2a_regs.h, commit\n * %s.\n"
           " * M(offset, words, stride, kind, mask, name), then V(value) or F(mask), each F with its own V(value)s. */\n" % COMMIT]
    for name, words, kind, *rest in METHODS:
        if name not in found:
            sys.exit("%s isn't in the header" % name)
        detail, stride = (rest + [None, None])[:2]
        mask, more = 0xFFFFFFFF, []
        if kind == "mask":
            mask = detail
        elif kind == "enum":
            values = detail or [v for k, v in found.items() if k.startswith(name + "_V_")]
            if not values:
                sys.exit("%s has no values" % name)
            more = ["V(0x%X)" % v for v in sorted(set(values))]
        elif kind == "bits":
            mask = 0
            for field in detail.split():
                whole = "%s_%s" % (name, field)
                mask |= found[whole]
                # the names of other fields can start the same way: take those that fit in this one
                low = (found[whole] & -found[whole]).bit_length() - 1
                values = sorted({v for k, v in found.items() if k.startswith(whole + "_") and k.removeprefix(name + "_") not in detail.split()
                                 and v <= found[whole] >> low and bin(found[whole]).count("1") > 1})
                more.append("F(0x%X)" % found[whole])
                more += ["V(0x%X)" % v for v in values]
        out.append("M(0x%04X, %d, %d, %s, 0x%X, %s)%s\n" % (found[name], words, stride or 4, kind.upper(), mask, name, "".join(" " + m for m in more)))
    with open(os.path.join(HERE, "methods.inc"), "w", encoding="utf-8", newline="\n") as f:
        f.writelines(out)


main()
