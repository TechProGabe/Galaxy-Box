#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests src/math/ and the C that patches put next to Petari's PowerPC assembly.

    python3 tests/math/test_math.py        needs clang++ (or CXX=...) and tools/petari.py sync

1. Assembly: every function is run beside the paired-single code it replaces (paired.py). With multiply-add rounded twice
   the bits must be equal; rounded once, as on the Wii, the result must be close.
2. Reference: every function against the formula it stands for, written separately here in double precision.
3. Inputs that are zero, denormal, huge, infinite or NaN; outputs that overlap inputs; denormals flushed as on the console.
4. No function in the game is left with assembly only (check_assembly.py).
5. With the pinned clang, if installed: compiles for the Xbox, prototypes agree with Petari's header, float math stays off
   the x87 unit, and nothing calls memcpy.
"""
import ctypes
import math
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PETARI = ROOT / "third_party" / "petari"
sys.path[:0] = [str(HERE), str(ROOT / "tools")]
import parse_petari  # noqa: E402
import setup  # noqa: E402
import check_assembly  # noqa: E402
from paired import INF, NAN, Machine, function_body  # noqa: E402

SOURCES = ["src/Game/Util/MathUtil.cpp", "src/JSystem/JMath/JMath.cpp", "src/JSystem/J3DGraphAnimator/J3DMtxBuffer.cpp",
           "src/JSystem/J3DGraphBase/J3DShapeMtx.cpp", "src/JSystem/J3DGraphBase/J3DStruct.cpp", "src/JSystem/J3DGraphBase/J3DTransform.cpp"]
KERNELS = sorted((ROOT / "src/math").glob("*.c"))
LIB = None


def run(command):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        raise RuntimeError(f"{command[0]} failed:\n" + "\n".join(result.stderr.splitlines()[:30]))
    return result.stdout


def build(folder):
    """One shared library with src/math and the patched Petari files, for this computer."""
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        raise RuntimeError("clang++ is needed: Petari's code uses Microsoft extensions. Or set CXX")
    # Petari's flags without the ones for a 32-bit Windows target. compat.h checks sizes that differ here and don't matter.
    drop = {*parse_petari.abi_flags()} - {"-fms-extensions", "-fms-compatibility", "-fno-rtti", "-fno-exceptions", "-fno-math-errno",
                                         "-ffunction-sections", "-fdata-sections", "-fcheck-new", "-fno-threadsafe-statics"}
    drop.add("-fno-strict-bool")  # too new for the clang on CI's Linux, and no function tested here reads a bool from data
    flags = [flag for flag in parse_petari.flags_for() if flag not in drop and flag != "-isystem" and "/lib/clang/" not in flag]
    # Without contract=off an ARM compiler joins a * b + c into one step, which the Xbox can't do.
    common = ["-O2", "-g0", "-fPIC", "-ffp-contract=off", "-fno-math-errno", "-ffunction-sections", "-fdata-sections"]
    jobs = [[cxx, "-x", "c", *common, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unknown-pragmas", "-c", path] for path in KERNELS]
    jobs += [[cxx, "-x", "c++", *flags, *common, "-nostdinc", "-fshort-wchar", "-fvisibility=hidden", "-Dstatic_assert(a,b)=", "-c", path]
             for path in [HERE / "shim.cpp", *(PETARI / source for source in SOURCES)]]
    objects = []
    running = []
    for number, job in enumerate(jobs):
        objects.append(Path(folder) / f"{number}.o")
        running.append((job, subprocess.Popen([str(p) for p in [*job, "-o", objects[-1]]], stderr=subprocess.PIPE, encoding="utf-8", errors="replace")))
    for job, process in running:
        errors = process.communicate()[1]
        if process.returncode:
            raise RuntimeError(f"{job[-1]}:\n" + "\n".join(errors.splitlines()[:30]))
    library = Path(folder) / "math.so"
    unused = ["-Wl,-dead_strip", "-Wl,-undefined,dynamic_lookup"] if sys.platform == "darwin" else ["-Wl,--gc-sections"]
    run([cxx, "-shared", *unused, *objects, "-o", library, *([] if sys.platform == "darwin" else ["-lm"])])
    return ctypes.CDLL(str(library))


# --- functions and their references -------------------------------------------------------------------

def norm(v):
    return math.sqrt(sum(x * x for x in v))


def cut(v, width):
    return [list(v[i:i + width]) for i in range(0, len(v), width)]


def flat(rows):
    return [x for row in rows for x in row]


def product(a, b, columns=4):
    """Row by column, with (0, 0, 0, 1) added below matrices of three rows."""
    a, b = cut(a, 4), cut(b, 4)
    if len(b) == 3:
        b = b + [[0, 0, 0, 1]]
    return flat([[sum(row[k] * b[k][j] for k in range(4)) for j in range(columns)] for row in a])


def solve(m):
    """The inverse of the left 3x3 part by Gauss-Jordan elimination, as three rows."""
    a = [cut(m, 4)[i][:3] + [float(i == j) for j in range(3)] for i in range(3)]
    for c in range(3):
        best = max(range(c, 3), key=lambda r: abs(a[r][c]))
        a[c], a[best] = a[best], a[c]
        a[c] = [x / a[c][c] for x in a[c]]
        for r in range(3):
            if r != c:
                a[r] = [x - a[r][c] * y for x, y in zip(a[r], a[c])]
    return [row[3:] for row in a]


def ref_inverse(m):
    rows, t = solve(m), [m[3], m[7], m[11]]
    return flat([row + [-sum(x * y for x, y in zip(row, t))] for row in rows]) + [1]


def ref_rotate(v, angle):
    """Rodrigues' formula applied to the three axes."""
    k = [x / norm(v) for x in v]
    columns = []
    for axis in range(3):
        e = [float(i == axis) for i in range(3)]
        crossed, along = cross(k, e), k[axis]
        columns.append([e[i] * math.cos(angle) + crossed[i] * math.sin(angle) + k[i] * along * (1 - math.cos(angle)) for i in range(3)])
    return flat([[columns[j][i] for j in range(3)] + [0] for i in range(3)])


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def hamilton(p, q):
    v = [p[3] * q[i] + q[3] * p[i] + c for i, c in enumerate(cross(p, q))]
    return v + [p[3] * q[3] - sum(p[i] * q[i] for i in range(3))]


def ref_quat(q):
    """Column j is q * axis j * conjugate(q) / |q|^2."""
    size = sum(x * x for x in q)
    conjugate = [-q[0], -q[1], -q[2], q[3]]
    columns = [hamilton(hamilton(q, [float(i == j) for i in range(4)]), conjugate) for j in range(3)]
    return flat([[columns[j][i] / size for j in range(3)] + [0] for i in range(3)])


def ref_hermite(x, t0, v0, d0, t1, v1, d1):
    t, width = (x - t0) / (t1 - t0), t1 - t0
    return (1 + 2 * t) * (1 - t) ** 2 * v0 + t * (1 - t) ** 2 * width * d0 + t * t * (3 - 2 * t) * v1 + t * t * (t - 1) * width * d1


def ref_lerp_quat(p, q, t):
    sign = -1 if sum(x * y for x, y in zip(p, q)) < 0 else 1
    return [a + t * (sign * b - a) for a, b in zip(p, q)]


def rows33(m):
    return flat([row[:3] for row in cut(m, 4)])


def scale_columns(m, s, width):
    return [x * (s[i % width] if i % width < 3 else 1) for i, x in enumerate(m)]


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def eye(n, columns=4):
    return [float(i == j) for i in range(n) for j in range(columns)]


def rotation(axis, s, c):
    i, j = {"x": (1, 2), "y": (2, 0), "z": (0, 1)}[axis.lower()]
    m = cut(eye(3), 4)
    m[i][i], m[j][j], m[i][j], m[j][i] = c, c, -s, s
    return flat(m)


VEC, MTX = 3, 12
SDK = {"vec": "src/RVL_SDK/mtx/vec.c", "mtx": "src/RVL_SDK/mtx/mtx.c", "mtxvec": "src/RVL_SDK/mtx/mtxvec.c", "quat": "src/RVL_SDK/mtx/quat.c",
       "mtx44": "src/RVL_SDK/mtx/mtx44.c", "jm": "libs/JSystem/include/JSystem/JMath/JMath.hpp", "jmc": "src/JSystem/JMath/JMath.cpp",
       "tv": "libs/JSystem/include/JSystem/JGeometry/TVec.hpp", "mu": "src/Game/Util/MathUtil.cpp",
       "tr": "src/JSystem/J3DGraphBase/J3DTransform.cpp", "sm": "src/JSystem/J3DGraphBase/J3DShapeMtx.cpp",
       "db": "libs/JSystem/include/JSystem/J3DGraphBase/J3DDrawBuffer.hpp", "mb": "libs/JSystem/include/JSystem/J3DGraphAnimator/J3DMtxBuffer.hpp"}


class F:
    """One function. args: 'a:3' a vector in, '>d:3' out, '=d:3' both, 't' a float. result: None, 'int', or the register that
    holds a float result. asm: 'file' or 'file:name' to compare with. alias: which inputs the output may be. exact: False when an
    estimate is involved. regs: other names the assembly has for an argument. finite: differs for infinite input. zero_sign: False when -0 and 0 may
    be swapped: the Wii negates the difference of two equal numbers, or adds 0 to the result."""

    def __init__(self, name, args, ref, asm=None, result=None, alias="", exact=True, regs=None, finite=False, zero_sign=True):
        self.name, self.ref, self.result, self.exact, self.regs = name, ref, result, exact, regs or {}
        self.finite, self.zero_sign = finite, zero_sign
        self.alias = alias.split()
        self.args = []
        for arg in args.split():
            kind = arg[0] if arg[0] in ">=" else "<"
            label, _, count = arg.lstrip(">=").partition(":")
            self.args.append((kind if count else "f", label, int(count or 1)))
        self.asm = None
        if asm:
            file, _, other = asm.partition(":")
            self.asm = function_body((PETARI / SDK[file]).read_text(encoding="utf-8", errors="replace"), other or name)

    def inputs(self, make):
        return {label: [ctypes.c_float(make()).value for _ in range(n)] for kind, label, n in self.args if kind != ">"}

    def call(self, values, alias=None):
        """Outputs of the C version: the changed arrays one after another, then the result."""
        function = getattr(LIB, self.name)
        function.restype = {None: None, "int": ctypes.c_int}.get(self.result, ctypes.c_float)
        buffers = {label: (ctypes.c_float * n)(*values.get(label, [7.0] * n)) for kind, label, n in self.args if kind != "f"}
        if alias:
            buffers[self.output] = buffers[alias]
        result = function(*(ctypes.c_float(values[label][0]) if kind == "f" else buffers[label] for kind, label, _ in self.args))
        changed = [x for kind, label, n in self.args if kind in ">=" for x in buffers[label][:n]]
        return changed + ([result] if self.result else [])

    @property
    def output(self):
        return next(label for kind, label, _ in self.args if kind in ">=")

    def interpret(self, values, fused, flush=False, alias=None):
        machine = Machine(fused, flush)
        for kind, label, n in self.args:
            if kind == "f":
                machine.set(label, (values[label][0],) * 2)
            else:
                machine.put(label, struct.pack(f">{n}f", *values.get(label, [7.0] * n)))
        if alias:
            machine.address[self.output] = machine.address[alias]
        for name, label in self.regs.items():
            machine.address[name] = machine.address[label]
        machine.run(self.asm)
        changed = [x for kind, label, n in self.args if kind in ">=" for x in machine.floats(label, n)]
        if self.result == "int":
            return changed + [machine.gpr["r3"]]
        return changed + ([machine.get(self.result)[0]] if self.result else [])

    def reference(self, values):
        out = self.ref(*(values[label] if kind != "f" else values[label][0] for kind, label, _ in self.args if kind != ">"))
        return list(out) if isinstance(out, (list, tuple)) else [out]


def functions():
    add, sub, mul = (lambda a, b: [x + y for x, y in zip(a, b)]), (lambda a, b: [x - y for x, y in zip(a, b)]), (lambda a, b: [x * y for x, y in zip(a, b)])
    same = lambda a: a  # noqa: E731
    unit = lambda a: [x / norm(a) for x in a]  # noqa: E731
    distance = lambda a, b: norm(sub(a, b))  # noqa: E731
    apply = lambda m, v: product(m, [*[c for x in v for c in (x, 0, 0, 0)], 1, 0, 0, 0], 1)  # noqa: E731
    turn = lambda m, v: [dot(row[:3], v) for row in cut(m, 4)]  # noqa: E731
    plus = lambda a, b, s: [x * s + y for x, y in zip(a, b)]  # noqa: E731
    invx = lambda m: flat([list(row) for row in zip(*solve(m))])  # noqa: E731
    v2 = dict(asm="vec", alias="a b", regs={"vec1": "a", "vec2": "b", "dst": "d"})
    return [
        # SDK
        F("PSVECAdd", "a:3 b:3 >d:3", add, **v2),
        F("PSVECSubtract", "a:3 b:3 >d:3", sub, **v2),
        F("PSVECScale", "src:3 >dst:3 mult", lambda a, s: [x * s for x in a], "vec", alias="src"),
        F("PSVECNormalize", "vec1:3 >dst:3", unit, "vec", alias="vec1", exact=False),
        F("PSVECMag", "v:3", norm, "vec", "sqmag", exact=False),
        F("C_VECMag", "v:3", norm, result="f"),
        F("PSVECDistance", "a:3 b:3", distance, "vec", "sqdist", exact=False),
        F("PSVECDotProduct", "vec1:3 vec2:3", dot, "vec", "f1"),
        F("PSVECCrossProduct", "vec1:3 vec2:3 >dst:3", cross, "vec", alias="vec1 vec2"),
        F("PSQUATMultiply", "p:4 q:4 >pq:4", hamilton, "quat", alias="p q"),
        F("PSQUATDotProduct", "p:4 q:4", dot, "quat", "dp"),
        F("PSMTXIdentity", ">m:12", lambda: eye(3), "mtx"),
        F("PSMTXCopy", "src:12 >dst:12", same, "mtx", alias="src"),
        F("PSMTXConcat", "mA:12 mB:12 >mAB:12", product, "mtx", alias="mA mB", finite=True, zero_sign=False),
        F("PSMTXInverse", "src:12 >inv:12", ref_inverse, "mtx", "int", alias="src", exact=False),
        F("PSMTXTrans", ">m:12 xT yT zT", lambda x, y, z: [1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z], "mtx"),
        F("PSMTXTransApply", "src:12 >dst:12 xT yT zT", lambda m, *t: [x + (t[i // 4] if i % 4 == 3 else 0) for i, x in enumerate(m)], "mtx", alias="src"),
        F("PSMTXScale", ">m:12 xS yS zS", lambda x, y, z: [x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0], "mtx"),
        F("PSMTXScaleApply", "src:12 >dst:12 xS yS zS", lambda m, *s: [x * s[i // 4] for i, x in enumerate(m)], "mtx", alias="src"),
        F("PSMTXQuat", ">m:12 q:4", ref_quat, "mtx", exact=False),
        F("PSMTXMultVec", "m:12 src:3 >dst:3", apply, "mtxvec", alias="src"),
        F("PSMTXMultVecSR", "m:12 src:3 >dst:3", turn, "mtxvec", alias="src"),
        F("PSMTX44Identity", ">m:16", lambda: eye(4), "mtx44"),
        F("PSMTX44Copy", "src:16 >dst:16", same, "mtx44", alias="src"),
        # Game
        F("t_KillElement", "pSrc:3 pKill:3 >pDst:3", lambda a, b: [x - dot(a, b) * y for x, y in zip(a, b)] + [dot(a, b)], "mu:PSVECKillElement", "dot",
          alias="pSrc pKill", zero_sign=False),
        F("t_vecScaleAdd", "=pA1:3 pA2:3 a3", lambda a, b, s: plus(b, a, s), "mu:vecScaleAdd"),
        F("t_PSvecBlend", "pA1:3 pA2:3 >pA3:3 a4 f2", lambda a, b, s, t: [x * s + y * t for x, y in zip(a, b)], "mu:PSvecBlend", alias="pA1 pA2"),
        # JMath
        F("t_Hermite", "p1 p2 p3 p4 p5 p6 p7", ref_hermite, "jm:JMAHermiteInterpolation", "ff25", zero_sign=False),
        F("t_copy3", ">dest:3 src:3", same, "jm:gekko_ps_copy3", alias="src"),
        F("t_copy6", ">dest:6 src:6", same, "jm:gekko_ps_copy6", alias="src"),
        F("t_copy12", ">pDest:12 pSrc:12", same, "jm:gekko_ps_copy12", alias="pSrc"),
        F("t_copy16", ">pDest:16 pSrc:16", same, "jm:gekko_ps_copy16", alias="pSrc"),
        F("t_ScaleAdd", "vec1:3 vec2:3 >dst:3 scale", plus, "jmc:JMAVECScaleAdd", alias="vec1 vec2"),
        F("t_Lerp", "a:3 b:3 >dst:3 t", lambda a, b, t: [x + (y - x) * t for x, y in zip(a, b)], "jmc:JMAVECLerp", alias="a b"),
        F("t_QuatLerp", "p:4 q:4 t >dst:4", ref_lerp_quat, alias="p q"),
        F("t_inlCopy", "src:3 >dest:3", same, "jm:PSVECCopy", alias="src"),
        F("t_inlAdd", "vec1:3 vec2:3 >dst:3", add, "jm:PSVECAdd", alias="vec1 vec2"),
        F("t_inlSubtract", "vec1:3 vec2:3 >dst:3", sub, "jm:PSVECSubtract", alias="vec1 vec2"),
        F("t_inlMultiply", "vec1:3 vec2:3 >dst:3", mul, "jm:PSVECMultiply", alias="vec1 vec2"),
        F("t_inlNegate", "src:3 >dst:3", lambda a: [-x for x in a], alias="src"),
        F("t_inlDot", "pA:3 pB:3", dot, "jm:PSVECDotProduct", "product"),
        F("t_inlSquareMag", "src:3", lambda a: dot(a, a), "jm:PSVECSquareMag", "ret"),
        F("t_inlSquareDistance", "a:3 b:3", lambda a, b: distance(a, b) ** 2, "jm:PSVECSquareDistance", "sqdist"),
        # JGeometry
        F("t_negateInternal", "a:3 >d:3", lambda a: [-x for x in a], alias="a"),
        F("t_mulInternal", "a:3 b:3 >d:3", mul, alias="a b"),
        F("t_vecFromVec", "v_a:3 >v_b:3", same, "tv:TVec3", alias="v_a"),
        F("t_vecFromTVec", "v_a:3 >v_b:3", same, "tv:TVec3", alias="v_a"),
        F("t_vecAssign", "v_a:3 >v_b:3", same, "tv:operator=", alias="v_a"),
        F("t_vecDot", "a:3 b:3", dot, "tv:dot", "_fp1"),
        F("t_vecSquared", "a:3 b:3", lambda a, b: distance(a, b) ** 2, "tv:squared", "sqdist"),
        F("t_vecScaleAddTo", "=dest:3 source:3 scale", lambda d, s, t: plus(s, d, t), "tv:scaleAdd"),
        # J3D
        F("t_CalcZ", "m:12 v:3", lambda m, v: apply(m, v)[2], "db:J3DCalcZValue", "out"),
        F("t_Mtx33Copy", "source:9 >destination:9", same, "sm:J3DPSMtx33Copy", alias="source"),
        F("t_Mtx33From34", "src:12 >dst:9", rows33, "sm:J3DPSMtx33CopyFrom34"),
        F("t_setNrmMtx", "source:12 >destination:9", rows33, "mb:setNrmMtx"),
        F("t_InverseTranspose", "src:12 >dst:9", invx, "tr:J3DPSCalcInverseTranspose", exact=False, regs={"r4": "dst"}),
        F("t_ScaleNrm", "=mtx:12 scl:3", lambda m, s: scale_columns(m, s, 4), "tr:J3DScaleNrmMtx"),
        F("t_ScaleNrm33", "=mtx:9 scale:3", lambda m, s: scale_columns(m, s, 3), "tr:J3DScaleNrmMtx33"),
        F("t_ProjConcat", "mtx1:12 mtx2:16 >dst:12", product, "tr:J3DMtxProjConcat", alias="mtx1"),
        F("t_setEffectMtx", "m:12 >d:16", lambda m: m + [0, 0, 0, 1]),
    ]


# --- comparing ---------------------------------------------------------------------------------------

def equal(a, b, zero_sign=True):
    """The same bits, except that any NaN equals any other."""
    return len(a) == len(b) and all((x != x and y != y) or (x == y and (not zero_sign or math.copysign(1, x) == math.copysign(1, y))) for x, y in zip(a, b))


def near(a, b, tolerance):
    size = max([1e-30, *(abs(x) for x in b if math.isfinite(x))])
    return len(a) == len(b) and all((x != x and y != y) or x == y or abs(x - y) <= tolerance * size for x, y in zip(a, b))


SPECIAL = [0.0, -0.0, 1.0, -1.0, 1e-42, -3e-45, 2.0 ** -126, 1e-22, -1e-22, 1e18, -1e18, 3e38]


class Math(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.all = functions()

    def each(self, count, make, body, only=lambda f: True):
        for f in filter(only, self.all):
            rng = random.Random(f.name)
            with self.subTest(f.name):
                for _ in range(count):
                    body(f, f.inputs(lambda: make(rng)))

    def test_same_bits_as_the_assembly(self):
        def check(f, values):
            for alias in [None, *f.alias]:
                got, want = f.call(values, alias), f.interpret(values, False, alias=alias)
                self.assertTrue(equal(got, want) if f.exact else near(got, want, 1e-6), f"{alias=}\n{values}\n{got}\n{want}")

        self.each(60, lambda rng: rng.uniform(-8, 8), check, lambda f: f.asm)

    def test_close_to_the_wii(self):
        def check(f, values):
            self.assertTrue(near(f.call(values), f.interpret(values, True), 2e-4), f"{values}")

        self.each(60, lambda rng: rng.uniform(-8, 8), check, lambda f: f.asm)

    def test_reference(self):
        def check(f, values):
            for alias in [None, *f.alias]:
                got, want = f.call(values, alias), f.reference(values)
                self.assertTrue(near(got, want, 2e-4), f"{alias=}\n{values}\n{got}\n{want}")

        self.each(60, lambda rng: rng.uniform(-8, 8), check)

    def test_zero_denormal_and_huge(self):
        def check(f, values):
            if "Inverse" in f.name:  # nothing is left of 1e-22 beside 1e18, so rounding decides
                values = {"src": [x if abs(x) < 1e6 else 1.0 for x in values["src"]]}
            got, want = f.call(values), f.interpret(values, False)
            if f.exact:
                self.assertTrue(equal(got, want, f.zero_sign), f"{values}\n{got}\n{want}")
            else:  # an infinite length is the one known difference
                overflow = any(not math.isfinite(x) for x in want + got)
                self.assertTrue(overflow or near(got, want, 1e-5), f"{values}\n{got}\n{want}")

        self.each(200, lambda rng: rng.choice(SPECIAL) if rng.random() < 0.6 else rng.uniform(-2, 2), check, lambda f: f.asm)

    def test_infinite_and_nan(self):
        def check(f, values):
            got, want = f.call(values), f.interpret(values, False)
            self.assertTrue(equal(got, want, f.zero_sign), f"{values}\n{got}\n{want}")

        self.each(100, lambda rng: rng.choice([INF, -INF, NAN]) if rng.random() < 0.15 else rng.uniform(-2, 2), check,
                  lambda f: f.asm and f.exact and not f.finite)

    def test_flushed_denormals(self):
        if not LIB.t_flush(1):
            self.skipTest("this computer can't flush denormals")
        LIB.t_flush(0)

        def check(f, values):
            LIB.t_flush(1)
            got = f.call(values)
            LIB.t_flush(0)
            want = f.interpret(values, False, True)
            self.assertTrue(equal(got, want, f.zero_sign), f"{values}\n{got}\n{want}")

        self.each(100, lambda rng: rng.uniform(-1, 1) * rng.choice([1, 1e-19, 1e-20]), check, lambda f: f.asm and f.exact)

    def test_zero_vectors_and_singular_matrices(self):
        by_name = {f.name: f for f in self.all}
        zero = {"vec1": [0.0] * 3, "v": [0.0] * 3, "a": [1.0, 2.0, 3.0], "b": [1.0, 2.0, 3.0]}
        self.assertTrue(all(x != x for x in by_name["PSVECNormalize"].call(zero)))
        self.assertTrue(all(x != x for x in by_name["PSVECNormalize"].interpret(zero, True)))
        for name in ("PSVECMag", "C_VECMag", "PSVECDistance"):
            self.assertEqual(by_name[name].call(zero), [0.0], name)
        flat_matrix = [1.0, 2.0, 3.0, 4.0, 2.0, 4.0, 6.0, 8.0, 0.0, 1.0, 0.0, 5.0]
        self.assertEqual(by_name["PSMTXInverse"].call({"src": flat_matrix}), [7.0] * 12 + [0])
        self.assertEqual(by_name["t_InverseTranspose"].call({"src": flat_matrix}), [7.0] * 9)
        self.assertEqual(by_name["t_InverseTranspose"].interpret({"src": flat_matrix}, True), [7.0] * 9)

    def test_square_roots(self):
        tiny = ctypes.c_float(1e-42).value
        for name in ("t_fastSqrtf", "t_JMASqrt", "t_JMAFastSqrt", "t_TUtilSqrt"):
            function = getattr(LIB, name)
            function.argtypes, function.restype = [ctypes.c_float], ctypes.c_float
            for x in (0.0, -0.0, -1.0, -4e30, -tiny, -INF):  # callers rely on getting the input back
                self.assertTrue(equal([function(x)], [ctypes.c_float(x).value]), f"{name}({x})")
            self.assertTrue(math.isnan(function(NAN)), name)
            for x in (1.0, 2.0, 0.3, 1e-20, 1e20, 3e38, *([tiny] if name != "t_TUtilSqrt" else [])):  # that one overflows, there too
                x = ctypes.c_float(x).value
                self.assertAlmostEqual(function(x) / math.sqrt(x), 1, delta=2e-7, msg=f"{name}({x})")
            if name != "t_TUtilSqrt":  # it refines, and gives NaN as the Wii does
                self.assertEqual(function(INF), INF, name)
        LIB.t_fastReciprocal.argtypes, LIB.t_fastReciprocal.restype = [ctypes.c_float], ctypes.c_float
        self.assertEqual([LIB.t_fastReciprocal(x) for x in (4.0, -0.5, 0.0, -0.0, INF)], [0.25, -2.0, INF, -INF, 0.0])

    def test_hermite_s16(self):
        body = function_body((PETARI / "src/JSystem/J3DGraphAnimator/J3DAnimation.cpp").read_text(encoding="utf-8"), "J3DHermiteInterpolation")
        rng = random.Random(1)
        LIB.t_HermiteS16.restype = ctypes.c_float
        for _ in range(500):
            start = rng.randrange(0, 200)
            keys = [start, rng.randrange(-32768, 32768), rng.randrange(-900, 900), start + rng.randrange(1, 90), rng.randrange(-32768, 32768), rng.randrange(-900, 900)]
            x = ctypes.c_float(rng.uniform(keys[0], keys[3])).value
            got = LIB.t_HermiteS16(ctypes.c_float(x), (ctypes.c_int16 * 6)(*keys))
            for fused in (False, True):
                machine = Machine(fused)
                machine.set("pp1", (x, x))
                for i, key in enumerate(keys):
                    machine.put(f"pp{i + 2}", struct.pack(">h", key))
                machine.run(body)
                want = machine.get("value")[0]
                self.assertTrue(got == want if not fused else abs(got - want) < 0.05, f"{keys} {x} {got} {want}")
            self.assertAlmostEqual(got, ref_hermite(x, *keys), delta=0.05)

    def test_quat_lerp_sign(self):
        body = function_body((PETARI / SDK["jmc"]).read_text(encoding="utf-8"), "JMAQuatLerp")
        f = next(f for f in self.all if f.name == "t_QuatLerp")
        rng = random.Random(2)
        for _ in range(200):
            p, q = ([ctypes.c_float(rng.uniform(-1, 1)).value for _ in range(4)] for _ in range(2))
            machine = Machine(False)
            machine.put("p", struct.pack(">4f", *p))
            machine.put("q", struct.pack(">4f", *q))
            machine.run(body)
            sign = -1 if machine.get("dp")[0] < 0 else 1
            self.assertTrue(near(f.call({"p": p, "q": q, "t": [1.0]}), [sign * x for x in q], 1e-6))

    def test_arrays(self):
        rng = random.Random(3)
        array = F("PSMTXMultVecArraySR", "m:12 srcBase:15 >dstBase:15 count", None, "mtxvec")
        concat = F("t_ArrayConcat", "mA:12 mB:60 >mAB:60 count", None, "tr:J3DPSMtxArrayConcat")
        for f, unit, one in ((array, 3, "PSMTXMultVecSR"), (concat, 12, "PSMTXConcat")):
            first, second, out = (label for kind, label, _ in f.args[:3])
            function = getattr(LIB, f.name)
            function.restype = None
            for count in (0, 1, 2, 5):
                for same in (False, True):
                    values = {label: [ctypes.c_float(rng.uniform(-8, 8)).value for _ in range(n)] for kind, label, n in f.args if kind == "<"}
                    source = (ctypes.c_float * (unit * 5))(*values[second])
                    target = source if same else (ctypes.c_float * (unit * 5))(*[7.0] * (unit * 5))
                    before = list(target)
                    function((ctypes.c_float * 12)(*values[first]), source, target, ctypes.c_ulong(count))
                    if count >= 2:  # what the Wii's vector loop needs
                        want = self.interpret_array(f, values, count, second if same else None)
                        self.assertTrue(equal(list(target), want), f"{f.name} {count} {same}")
                    else:
                        self.assertEqual(list(target)[unit * count:], before[unit * count:])
                        single = next(g for g in self.all if g.name == one)
                        labels = [label for kind, label, _ in single.args]
                        want = single.reference({labels[0]: values[first], labels[1]: values[second][:unit]})
                        self.assertTrue(near(list(target)[:unit * count], want[:unit * count], 1e-5))

    @staticmethod
    def interpret_array(f, values, count, alias):
        machine = Machine(False)
        for kind, label, n in f.args[:3]:
            machine.put(label, struct.pack(f">{n}f", *values.get(label, [7.0] * n)))
        if alias:
            machine.address[f.output] = machine.address[alias]
        machine.gpr["count"] = count
        machine.run(f.asm)
        return machine.floats(f.output, f.args[2][2])

    def test_rotations(self):
        rng = random.Random(4)
        body = function_body((PETARI / SDK["mtx"]).read_text(encoding="utf-8"), "PSMTXRotTrig")
        axis_body = function_body((PETARI / SDK["mtx"]).read_text(encoding="utf-8"), "__PSMTXRotAxisRadInternal")
        for axis in "xyzXYZw":
            s, c = (ctypes.c_float(f(0.7)).value for f in (math.sin, math.cos))
            for s, c in ((s, c), (0.0, 1.0)):
                out = (ctypes.c_float * 12)(*[7.0] * 12)
                LIB.PSMTXRotTrig(out, ctypes.c_char(axis.encode()), ctypes.c_float(s), ctypes.c_float(c))
                machine = Machine(False)
                machine.put("m", struct.pack(">12f", *[7.0] * 12))
                machine.gpr["axis"] = ord(axis)
                machine.set("sinA", (s, s))
                machine.set("cosA", (c, c))
                machine.run(body)
                self.assertTrue(equal(list(out), machine.floats("m", 12)), axis)
                self.assertTrue(near(list(out), rotation(axis, s, c) if axis != "w" else [7.0] * 12, 1e-7), axis)
        for _ in range(200):
            axis = [ctypes.c_float(rng.uniform(-3, 3)).value for _ in range(3)]
            angle = ctypes.c_float(rng.uniform(-7, 7)).value
            out = (ctypes.c_float * 12)(*[7.0] * 12)
            LIB.PSMTXRotAxisRad(out, (ctypes.c_float * 3)(*axis), ctypes.c_float(angle))
            machine = Machine(True)
            machine.put("m", struct.pack(">12f", *[7.0] * 12))
            machine.put("axis", struct.pack(">3f", *axis))
            machine.set("sT", (ctypes.c_float(math.sin(angle)).value,) * 2)
            machine.set("cT", (ctypes.c_float(math.cos(angle)).value,) * 2)
            machine.run(axis_body)
            self.assertTrue(near(list(out), machine.floats("m", 12), 1e-6))
            self.assertTrue(near(list(out), ref_rotate(axis, angle), 1e-6))

    def test_envelopes(self):
        """Skinning. Petari mixes C and assembly here, so the four pieces of assembly are run in the C code's order."""
        text = (PETARI / SOURCES[2]).read_text(encoding="utf-8")
        body = function_body(text[text.index("#else", text.index("calcWeightEnvelopeMtx() {")):], "J3DMtxBuffer::calcWeightEnvelopeMtx")
        pieces = re.findall(r"asm\s*\{(.*?)\}", body, re.DOTALL)
        self.assertEqual(len(pieces), 4)
        rng = random.Random(5)
        real = lambda n: [ctypes.c_float(rng.uniform(-4, 4)).value for _ in range(n)]  # noqa: E731
        for _ in range(20):
            mixes = [rng.randrange(1, 5) for _ in range(4)]
            index = [rng.randrange(6) for _ in range(sum(mixes))]
            weights, inverse, world = [abs(x) / 4 for x in real(sum(mixes))], real(72), real(72)
            flags = [rng.choice([0, 1, 1]) for _ in range(6)]
            out, out_flags = (ctypes.c_float * 48)(*[7.0] * 48), (ctypes.c_uint8 * 4)(*[9] * 4)
            LIB.t_Envelope(4, (ctypes.c_uint8 * 4)(*mixes), (ctypes.c_uint16 * len(index))(*index), (ctypes.c_float * len(weights))(*weights),
                           (ctypes.c_float * 72)(*inverse), (ctypes.c_float * 72)(*world), (ctypes.c_uint8 * 6)(*flags), out, out_flags)
            machine = Machine(False)
            machine.put("weights", struct.pack(f">{len(weights) + 1}f", 0.0, *weights))
            machine.put("var_r7", struct.pack(">2f", 0.0, 1.0))
            machine.put("inverse", struct.pack(">72f", *inverse))
            machine.put("world", struct.pack(">72f", *world))
            machine.put("out", struct.pack(">48f", *[7.0] * 48))
            machine.run(pieces[0])
            at = 0
            for i, mix in enumerate(mixes):
                machine.gpr["weightAnmMtx"] = machine.address["out"] + 48 * i
                machine.run(pieces[1])
                want = [0.0] * 12
                for j in index[at:at + mix]:
                    machine.gpr["invMtx"] = machine.address["inverse"] + 48 * j
                    machine.gpr["worldMtx"] = machine.address["world"] + 48 * j
                    machine.run(pieces[2])
                    want = [x + y * weights[at] for x, y in zip(want, product(world[12 * j:12 * j + 12], inverse[12 * j:12 * j + 12]))]
                    at += 1
                machine.run(pieces[3])
                self.assertTrue(near(list(out)[12 * i:12 * i + 12], want, 1e-5))
                self.assertEqual(out_flags[i], int(all(flags[j] for j in index[at - mix:at])))
            self.assertTrue(equal(list(out), machine.floats("out", 48)))

    def test_projections(self):
        f32 = ctypes.c_float

        def call(name, size, *args):
            out = (f32 * size)(*[7.0] * size)
            getattr(LIB, name)(out, *(f32(x) for x in args))
            return list(out)

        t, b, l, r, n, f = 200.0, -100.0, -320.0, 300.0, 5.0, 1000.0
        ortho = call("C_MTXOrtho", 16, t, b, l, r, n, f)
        light = call("C_MTXLightOrtho", 12, t, b, l, r, 0.5, -0.5, 0.5, 0.25)
        for x, y, z, want in ((l, b, -n, (-1, -1, -1)), (r, t, -f, (1, 1, 0))):  # GX depth runs from -1 to 0
            got = [dot(row, (x, y, z, 1)) for row in cut(ortho, 4)]
            self.assertTrue(near(got, [*want, 1], 1e-5), f"{got}")
            got = [dot(row, (x, y, z, 1)) for row in cut(light, 4)]
            self.assertTrue(near(got, [want[0] * 0.5 + 0.5, want[1] * -0.5 + 0.25, 1], 1e-5), f"{got}")
        k = 1 / math.tan(math.radians(30))
        want = [k / 1.2 * 0.5, 0, -0.5, 0, 0, k * -0.5, -0.25, 0, 0, 0, -1, 0]
        self.assertTrue(near(call("C_MTXLightPerspective", 12, 60, 1.2, 0.5, -0.5, 0.5, 0.25), want, 1e-6))

    def test_quaternions(self):
        rng = random.Random(6)
        f32 = ctypes.c_float
        for number in range(400):
            q = [rng.gauss(0, 1) for _ in range(4)]
            if number % 2:
                q[3] *= 0.01  # a trace below zero takes the other path
            q = [x / norm(q) for x in q]
            out = (f32 * 4)()
            LIB.C_QUATMtx(out, (f32 * 12)(*ref_quat(q)))
            sign = 1 if dot(out, q) > 0 else -1
            self.assertTrue(near([sign * x for x in out], q, 2e-6), f"{q} {list(out)}")
            p = [rng.gauss(0, 1) for _ in range(4)]
            p = [x / norm(p) for x in p] if number % 5 else [x + 1e-5 * y for x, y in zip(q, p)]
            t = rng.choice([0.0, 1.0, rng.random()])
            LIB.C_QUATSlerp((f32 * 4)(*p), (f32 * 4)(*q), out, f32(t))
            cosine = dot(p, q)
            angle = math.acos(min(1.0, abs(cosine)))
            a, b = (math.sin((1 - t) * angle) / math.sin(angle), math.sin(t * angle) / math.sin(angle)) if angle > 1e-3 else (1 - t, t)
            self.assertTrue(near(list(out), [a * x + math.copysign(b, cosine) * y for x, y in zip(p, q)], 5e-5), f"{p} {q} {t}")
        LIB.C_QUATMtx(out, (f32 * 12)(-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0))  # not a rotation: the root is 0
        self.assertTrue(all(math.isfinite(x) for x in out))

    def test_quantized_stores(self):
        """Stores cut the fraction and clamp. A NaN gives 0 here; what the Wii gives isn't known."""
        header = (PETARI / "libs/RVL_SDK/include/revolution/os.h").read_text(encoding="utf-8")
        fast = (PETARI / "libs/RVL_SDK/include/revolution/os/OSFastCast.h").read_text(encoding="utf-8")
        rng = random.Random(7)
        inputs = [0.0, -0.0, 0.99, -0.99, 254.99, 255.0, 256.0, 32766.9, 32767.0, 32768.0, -32767.9, -32768.0, -32769.0, 65534.9, 65535.0, 65536.0,
                  -1.0, 1e-42, 1e30, -1e30, INF, -INF, *(rng.uniform(-70000, 70000) for _ in range(500))]
        for name, text, function, form, pointer in (("t_f32tos16", header, "__OSf32tos16", ">h", "tmpPtr"), ("t_f32tou8", header, "__OSf32tou8", ">B", "tmpPtr"),
                                                    ("t_f32tou16", fast, "__OSf32tou16", ">H", "ptr")):
            body = function_body(text, function)
            for x in inputs:
                x = ctypes.c_float(x).value
                machine = Machine(True)
                machine.put(pointer, bytes(4))
                machine.set("inF", (x, x))
                machine.set("in", (x, x))
                machine.run(body)
                self.assertEqual(getattr(LIB, name)(ctypes.c_float(x)), struct.unpack_from(form, machine.memory, machine.address[pointer])[0], f"{name}({x})")
            self.assertEqual(getattr(LIB, name)(ctypes.c_float(NAN)), 0)
        LIB.t_u16tof32.restype = LIB.t_FAbs.restype = LIB.t_FSelect.restype = ctypes.c_float
        self.assertEqual([LIB.t_u16tof32(x) for x in (0, 1, 32768, 65535)], [0.0, 1.0, 32768.0, 65535.0])
        self.assertTrue(equal([LIB.t_FAbs(ctypes.c_float(x)) for x in (-0.0, -2.0, 3.0, -INF)], [0.0, 2.0, 3.0, INF]))
        # fsel takes the first for -0 and the second for NaN
        self.assertEqual([LIB.t_FSelect(ctypes.c_float(x), ctypes.c_float(1), ctypes.c_float(2)) for x in (1, 0.0, -0.0, -1e-42, -1, NAN)], [1, 1, 1, 2, 2, 2])

    def test_copies_keep_every_bit(self):
        """The game copies whole structures with these, not only floats: a signalling NaN and any integer must survive."""
        words = [0x7F800001, 0xFFFFFFFF, 1, 0x80000000, 0x12345678, 0x7FA00000, 0xFF800001, 0, 5, 6, 7, 8, 9, 10, 11, 12]
        for name, count, source_first in (("t_copy3", 3, False), ("t_copy6", 6, False), ("t_copy12", 12, False), ("t_copy16", 16, False), ("t_SRTAssign", 5, True),
                                          ("PSMTXCopy", 12, True), ("PSMTX44Copy", 16, True)):
            source, target = (ctypes.c_uint32 * 16)(*words), (ctypes.c_uint32 * 16)(*[0xAA] * 16)
            getattr(LIB, name)(*((source, target) if source_first else (target, source)))
            self.assertEqual(list(target), words[:count] + [0xAA] * (16 - count), name)


class Assembly(unittest.TestCase):
    def test_nothing_is_left(self):
        self.assertEqual(check_assembly.check(), [])

    def test_the_check_notices(self):
        """Each kind of gap found in Petari, and the ways of filling it."""
        only = "void f(int a) {\n#ifdef __MWERKS__\n asm { fabs a, a }\n%s#endif\n}\n"
        inline = "#ifdef __MWERKS__\ninline f32 g(f32 x) { __asm { frsqrte x, x } }\n#else\n%s\n#endif\n"
        for text, problems in ((only % "", 1), (only % "#else\n // later\n", 1), (only % "#else\n a = 1;\n", 0), (inline % "f32 g(f32);", 1),
                               (inline % "inline f32 g(f32 x) { return x; }", 0), ("asm void h() { blr }", 1), ("// asm\n", 0),
                               ("#ifndef __MWERKS__\nint a;\n#else\nasm { blr }\n#endif", 0),
                               ("#if defined(__MWERKS__) || defined(GXB_PORT)\nint a;\n#else\nint b;\n#endif", 0),
                               ("#if VERSION != SHIELD && defined(__MWERKS__)\nasm { blr }\n#endif", 1)):
            self.assertEqual(len(check_assembly.scan(text)[1]), problems, text)

    def test_missing_sdk_math_is_noticed(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder) / "src"
            game.mkdir()
            (game / "a.cpp").write_text("void a() { PSMTXConcat(m, m, m); PSMTXReflect(m); PSMTXOwn(m); }\nvoid PSMTXOwn(Mtx m) { }\n")
            found = check_assembly.check(petari=Path(folder), folders=["src"], harmless={})
            self.assertEqual(found, ["src/a.cpp: calls PSMTXReflect, which src/math/ doesn't have"])


class Xbox(unittest.TestCase):
    """What the pinned compiler makes of it. Nothing here runs on an Xbox."""

    @classmethod
    def setUpClass(cls):
        pins = setup.load_pins()
        cls.bin, cls.sdk = setup.tool_dir(pins, "llvm") / "bin", setup.tool_dir(pins, "sdk")
        if not any(cls.bin.glob("clang*")):
            raise unittest.SkipTest("the toolchain is missing: tools/setup.py")

    def compile(self, folder, source, flags):
        target = Path(folder) / "out.o"
        run([self.bin / "clang", *flags, "-O2", "-c", source, "-o", target])
        return target

    def kernel_flags(self):
        clang_include = self.bin.parent / "lib/clang/24/include"
        return [*parse_petari.abi_flags(c_file=True), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-include", "picolibc.h", "-D_XBOX", "-DXBOX",
                "-isystem", self.sdk / "include", "-isystem", clang_include]

    def test_kernels(self):
        with tempfile.TemporaryDirectory() as folder:
            for source in KERNELS:
                target = self.compile(folder, source, self.kernel_flags())
                missing = set(re.findall(r" U _(\w+)", run([self.bin / "llvm-nm", target])))
                allowed = {"sin", "cos", "sincos", "tan", "acos"}
                self.assertLessEqual({name for name in missing if not name.startswith("PS")}, allowed, source.name)
                listing = run([self.bin / "llvm-objdump", "-d", "--no-show-raw-insn", target])
                x87 = set(re.findall(r"^\s*[0-9a-f]+:\s+(f\w+)", listing, re.MULTILINE))
                self.assertLessEqual(x87, {"flds", "fldl", "fstps", "fstpl"}, f"{source.name}: x87 may move values, not compute")

    def test_prototypes_match_petari(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "both.cpp"
            transform = (PETARI / "src/JSystem/J3DGraphBase/J3DTransform.cpp").read_text(encoding="utf-8")
            buffer = (PETARI / SOURCES[2]).read_text(encoding="utf-8")
            declared = re.search(r'extern "C" \{\nint gxb_.*?\n\}', transform, re.DOTALL)[0] + re.search(r'extern "C" void gxb_mtx_concat_madd.*?;', buffer)[0]
            header = ROOT / "src/math/gxb_math.h"
            source.write_text(f'#include <revolution/mtx.h>\n#include "{header.as_posix()}"\n{declared}\n', encoding="utf-8")
            self.compile(folder, source, parse_petari.flags_for())


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as build_folder:
        try:
            LIB = build(build_folder)
        except RuntimeError as error:
            sys.exit(f"FAIL: {error}")
        unittest.main(verbosity=1)
