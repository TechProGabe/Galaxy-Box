# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the paired-single assembly in Petari's sources, so our C can be compared with the code it replaces.

Only the instructions those functions use. Registers hold two Python floats that are always single-precision values.
Two ways to round a multiply-add: as the Wii does (once), or like a CPU without that instruction (after the multiply and
again after the add). In the second way plain C must give the same bits. frsqrte and fres, estimates on the Wii, are exact.
"""
import ctypes
import math
import re
import struct

INF = float("inf")
NAN = float("nan")
TINY = 2.0 ** -126  # the smallest normal single


def single(x):
    """Round to single precision."""
    return ctypes.c_float(x).value


def f32_bytes(values):
    return b"".join(struct.pack(">f", v) for v in values)


def function_body(text, name):
    """The body of the first definition of name(...), with comments and what only other compilers see removed."""
    text = re.sub(r"/\*.*?\*/|//[^\n]*", " ", text, flags=re.DOTALL)
    for match in re.finditer(r"(?<![\w:])" + re.escape(name) + r"\s*\(", text):
        depth, at = 1, match.end()
        while depth:
            depth += {"(": 1, ")": -1}.get(text[at], 0)
            at += 1
        rest = re.match(r"[\s\w]*\{", text[at:])
        if not rest:
            continue
        start = at + rest.end()
        depth, at = 1, start
        while depth:
            depth += {"{": 1, "}": -1}.get(text[at], 0)
            at += 1
        # Our own bodies are in #else, where a copy of the braces would break the count, so none may be unbalanced.
        body = re.sub(r"^\s*#\s*ifndef __MWERKS__.*?^\s*#\s*else", "", text[start:at - 1], flags=re.DOTALL | re.MULTILINE)
        body = re.sub(r"^\s*#\s*else.*?^\s*#\s*endif", "", body, flags=re.DOTALL | re.MULTILINE)
        if re.search(r"\b(ps_|psq_|frsqrte|fres|lfs|f(add|sub|mul|div)s)", body):
            return body
    raise ValueError(f"no assembly found for {name}")


MNEMONIC = re.compile(r"^(psq?_\w+|f[a-z]+|lfsu?|lhz|lha|lbz|stfsu?|lfd|stfd|b[a-z]*|cmplwi|ori|li|addis?|subi|mtctr|stwu|nofralloc)\b-?\s*(.*)$")


def program(body):
    """[(mnemonic, [operands])] and {label: index}. Assignments of constants or names become 'set'."""
    names = dict(re.findall(r"^\s*#\s*define\s+(\w+)\s+(\w+)\s*$", body, re.MULTILINE))
    body = re.sub(r"^\s*#[^\n]*", "", body, flags=re.MULTILINE)
    code, labels = [], {}
    for line in re.split(r"[\n;{}]", body):
        line = line.strip()
        label = re.match(r"^(\w+):\s*(.*)$", line)
        if label and label[1] not in ("case", "default"):
            labels[label[1]] = len(code)
            line = label[2]
        found = MNEMONIC.match(line)
        if found:
            operands = [part.strip() for part in found[2].split(",")] if found[2].strip() else []
            code.append((found[1], [re.sub(r"\w+", lambda m: names.get(m[0], m[0]), part) for part in operands]))
            continue
        assign = re.match(r"^(?:__REGISTER |register )?(?:f32 )?(\w+)\s*=\s*(-?[\d.]+)[fF]?$", line)
        if assign:
            code.append(("set", [assign[1], float(assign[2])]))
            continue
        assign = re.match(r"^(?:__REGISTER |register )(?:f32 )(\w+)\s*=\s*(\w+)$", line)
        if assign:
            code.append(("fmr", [assign[1], assign[2]]))
    return code, labels


QUANTIZED = {2: (">B", 0, 255), 3: (">H", 0, 65535), 5: (">h", -32768, 32767)}  # what OSInitFastCast sets up


class Machine:
    def __init__(self, fused, flush=False):
        self.fused, self.flush = fused, flush
        self.memory = bytearray(64)
        self.address = {}
        self.fpr = {}
        self.gpr = {}
        self.compare = None
        self.counter = 0
        self.put("Unit01", f32_bytes([0.0, 1.0]))

    # memory
    def put(self, name, data):
        self.address[name] = len(self.memory)
        self.memory += data + bytes(16)

    def floats(self, name, count):
        at = self.address[name]
        return [struct.unpack_from(">f", self.memory, at + 4 * i)[0] for i in range(count)]

    # registers
    @staticmethod
    def key(name):
        return re.sub(r"^fp?(\d+)$", r"f\1", name)

    def get(self, name):
        return self.fpr.get(self.key(name), (NAN, NAN))  # some code names a register whose value it doesn't use

    def set(self, name, value):
        self.fpr[self.key(name)] = value

    # arithmetic
    def round(self, x):
        x = single(x)
        return math.copysign(0.0, x) if self.flush and abs(x) < TINY else x

    def mul(self, a, b):
        return self.round(a * b)

    def add(self, a, b):
        return self.round(a + b)

    def madd(self, a, c, b):
        # The product of two singles is exact in a double; only the sum can round before the last step.
        return self.round((a * c if self.fused else self.mul(a, c)) + b)

    def divide(self, a, b):
        if b == 0:
            return NAN if a == 0 or a != a else math.copysign(INF, a) * math.copysign(1.0, b)
        return self.round(a / b)

    def rsqrt(self, x):
        if x != x or x < 0:
            return NAN
        return INF if x == 0 else self.round(1.0 / math.sqrt(x))

    def where(self, operand):
        """Address and base register of 'offset(register)'."""
        offset, base = re.match(r"^(\w*)\((\w+)\)$", operand).groups()
        if base not in self.gpr:
            self.gpr[base] = self.address[base]
        return self.gpr[base] + (int(offset, 0) if offset else 0), base

    def load(self, at, kind):
        if kind == 0:
            return struct.unpack_from(">f", self.memory, at)[0], 4
        form = QUANTIZED[kind][0]
        return float(struct.unpack_from(form, self.memory, at)[0]), struct.calcsize(form)

    def store(self, at, value, kind):
        if kind == 0:
            struct.pack_into(">f", self.memory, at, value)
            return 4
        form, low, high = QUANTIZED[kind]
        struct.pack_into(form, self.memory, at, int(min(max(value, low), high)))
        return struct.calcsize(form)

    def run(self, body):
        code, labels = program(body)
        at = 0
        while at < len(code):
            name, ops = code[at]
            at += 1
            target = self.step(name, ops)
            if target == "return":
                return
            if target is not None:
                at = labels[target]

    def step(self, name, ops):
        if name in ("psq_l", "psq_lu"):
            where, base = self.where(ops[1])
            first, size = self.load(where, int(ops[3]))
            self.set(ops[0], (first, 1.0 if int(ops[2], 0) else self.load(where + size, int(ops[3]))[0]))
            if name == "psq_lu":
                self.gpr[base] = where
        elif name in ("psq_st", "psq_stu"):
            where, base = self.where(ops[1])
            size = self.store(where, self.get(ops[0])[0], int(ops[3]))
            if not int(ops[2], 0):
                self.store(where + size, self.get(ops[0])[1], int(ops[3]))
            if name == "psq_stu":
                self.gpr[base] = where
        elif name in ("lfs", "lfsu"):
            where, base = self.where(ops[1])
            self.set(ops[0], (self.load(where, 0)[0],) * 2)
            if name == "lfsu":
                self.gpr[base] = where
        elif name == "stfs":
            self.store(self.where(ops[1])[0], self.get(ops[0])[0], 0)
        elif name in ("lha", "lhz", "lbz"):
            self.gpr[ops[0]] = struct.unpack_from({"lha": ">h", "lhz": ">H", "lbz": ">B"}[name], self.memory, self.where(ops[1])[0])[0]
        elif name == "set":
            self.set(ops[0], (single(ops[1]),) * 2)
        elif name.startswith("ps_") and name != "ps_cmpo0":
            self.set(ops[0], self.paired(name[3:], [self.get(op) for op in ops[1:]]))
        elif name in ("ps_cmpo0", "fcmpu"):
            self.compare = self.get(ops[1])[0] == self.get(ops[2])[0]
        elif name == "cmplwi":
            self.compare = self.gpr[ops[0]] == ord(ops[1].strip("'"))
        elif name == "ori":
            self.gpr[ops[0]] = self.gpr[ops[1]] | int(ops[2], 0)
        elif name in ("li", "addi", "addis", "subi"):
            if ops[-1].endswith("@ha"):
                self.gpr[ops[0]] = self.address[ops[-1][:-3]]
            elif not ops[-1].endswith("@l") and not ops[0] in ("sp", "r1"):
                value = int(ops[-1], 0) * (-1 if name == "subi" else 1)
                if name != "li" and ops[1] != "0":
                    if ops[1] not in self.gpr:
                        self.gpr[ops[1]] = self.address[ops[1]]
                    value += self.gpr[ops[1]]
                self.gpr[ops[0]] = value
        elif name == "mtctr":
            self.counter = self.gpr[ops[0]]
        elif name == "bdnz":
            self.counter -= 1
            assert self.counter >= 0, "the loop would run 4 billion times"
            return ops[0] if self.counter else None
        elif name == "blr":
            return "return"
        elif name in ("b", "beq", "bne"):
            return ops[0] if name == "b" or self.compare == (name == "beq") else None
        elif name in ("stwu", "stfd", "lfd", "nofralloc"):
            pass  # saves registers, which nothing here depends on
        else:
            result = self.scalar(name, [self.get(op)[0] for op in ops[1:]])
            self.set(ops[0], (result, result))
        return None

    def scalar(self, name, v):
        if name == "fdivs":
            return self.divide(*v)
        if name == "frsqrte":
            return self.rsqrt(v[0])
        if name == "fres":
            return self.divide(1.0, v[0])
        if name in ("frsp", "fmr"):
            return v[0]
        if name == "fabs":
            return abs(v[0])
        if name == "fsel":
            return v[1] if v[0] >= 0 else v[2]
        return self.arithmetic(name[1:-1], v)

    def arithmetic(self, name, v):
        if name == "add":
            return self.add(v[0], v[1])
        if name == "sub":
            return self.add(v[0], -v[1])
        if name == "mul":
            return self.mul(v[0], v[1])
        if name == "neg":
            return -v[0]
        sign = -1.0 if name.startswith("n") else 1.0
        return sign * self.madd(v[0], v[1], -v[2] if name.endswith("msub") else v[2])

    def paired(self, name, v):
        if name.startswith("merge"):
            return v[0][int(name[5])], v[1][int(name[6])]
        if name == "sum0":
            return self.add(v[0][0], v[2][1]), v[1][1]
        if name == "sum1":
            return v[1][0], self.add(v[0][0], v[2][1])
        if name[-1] in "01":  # the second factor's one half goes to both
            half = int(name[-1])
            v = [v[0], (v[1][half],) * 2, *v[2:]]
            name = name[:-2]
        return tuple(self.arithmetic(name, [x[i] for x in v]) for i in (0, 1))
