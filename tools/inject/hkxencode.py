# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Saruzoru

import json
import re
import struct
from pathlib import Path

from graphdiff import EVENT_FIELDS, VARIABLE_FIELDS
from hkxpack import LAYOUTS, PRIM, STRUCTS, type_size

REMAP = json.loads((Path(__file__).parent / "remap.json").read_text())
R_EVENT, R_VAR, R_PROP = 0, 1, 2
DONT_DEALLOCATE = 0x80000000

_EXTRA_RUNTIME_ARRAYS = {
    "BSDirectAtModifier": [0xDC], "BSOffsetAnimationGenerator": [0x84, 0x94],
    "BSRagdollContactListenerModifier": [0x84], "hkbBehaviorGraph": [0x5C, 0x74, 0x114, 0x124],
    "hkbBlenderGenerator": [0x7C, 0x8C], "hkbBlendingTransitionEffect": [0x7C], "hkbClipGenerator": [0x84, 0xEC],
    "hkbEvaluateExpressionModifier": [0x6C], "hkbPoseMatchingGenerator": [0x7C, 0x8C],
    "hkbStateMachine": [0xBC, 0xCC, 0xDC, 0xEC], "hkbTwistModifier": [0x7C, 0x8C],
}

def _runtime_array_caps(cls):
    members = LAYOUTS[cls][1]
    bindable = any(n == "variableBindingSet" and off == 0x10 for n, _, off in members)
    return ([0x24] if bindable else []) + _EXTRA_RUNTIME_ARRAYS.get(cls, [])

def _align(buf, n=16):
    while len(buf) % n:
        buf.append(0)

class _Ctx:
    def __init__(self, index_of):
        self.region = bytearray()
        self.locals = []
        self.ptrs = []
        self.symbols = {}
        self.index_of = index_of or (lambda kind, name: 0)

def _symbol_kind(owner, member, struct_val):
    if (owner, member) in EVENT_FIELDS:
        return R_EVENT
    if (owner, member) in VARIABLE_FIELDS:
        return R_VAR
    if owner == "hkbVariableBindingSetBinding" and member == "variableIndex":
        return R_PROP if struct_val.get("bindingType", 0) == 1 else R_VAR
    return None

def _write_inline(ctx, t, at, val, owner, member, struct_val, deferred, element):

    r = ctx.region
    if isinstance(t, str):
        if t == "ptr":
            if val is not None:
                ctx.ptrs.append((at, val))
            return
        if t == "str":
            if val is not None:
                deferred.append(("str", at, val, element))
            return
        if t == "i32":
            kind = _symbol_kind(owner, member, struct_val)
            if kind is not None and isinstance(val, str):
                ctx.symbols[at] = (kind, val)
                val = ctx.index_of(kind, val)
        size, fmt = PRIM[t]
        if isinstance(val, (list, tuple)):
            struct.pack_into(fmt, r, at, *val)
        else:
            struct.pack_into(fmt, r, at, val)
        return
    kind = t[0]
    if kind in ("enum", "flags"):
        struct.pack_into(PRIM[t[1]][1], r, at, val)
        return
    if kind == "struct":
        sname = t[1]
        for n, mt, mo in STRUCTS[sname][1]:
            _write_inline(ctx, mt, at + mo, val[n], sname, n, val, deferred, element)
        return
    if kind == "arr":
        n = len(val)
        struct.pack_into("<i", r, at + 8, n)
        struct.pack_into("<I", r, at + 12, n | DONT_DEALLOCATE)
        if n:
            deferred.append(("arr", at, (t[1], val), element))
        return
    raise KeyError(t)

def _flush(ctx, deferred, top):

    r = ctx.region
    prev_str = False
    for what, src, payload, _ in deferred:
        if what == "str":
            if top or prev_str:
                _align(r)
            dst = len(r)
            r += payload.encode("latin1") + b"\0"
            ctx.locals.append((src, dst))
            prev_str = True
        else:
            et, items = payload
            _align(r)
            dst = len(r)
            es = type_size(et)
            r += bytes(es * len(items))
            ctx.locals.append((src, dst))
            sub = []
            for k, item in enumerate(items):
                _write_inline(ctx, et, dst + k * es, item, None, None, None, sub, k)
            _flush(ctx, sub, False)
            prev_str = False

def encode(cls, value, index_of=None):

    size, members = LAYOUTS[cls]
    ctx = _Ctx(index_of)
    ctx.region = bytearray(size)
    _align(ctx.region)
    for off in _runtime_array_caps(cls):
        struct.pack_into("<I", ctx.region, off, DONT_DEALLOCATE)
    deferred = []
    for name, t, off in members:
        _write_inline(ctx, t, off, value[name], cls, name, value, deferred, None)
    _flush(ctx, deferred, True)
    _align(ctx.region)
    remaps = []
    for off in _remap_places(cls, ctx.region, dict(ctx.locals)):
        if off in ctx.symbols:
            kind, name = ctx.symbols.pop(off)
            remaps.append((off, kind, name))
    if ctx.symbols:
        raise ValueError(f"{cls}: symbols outside remap.json fields: {ctx.symbols}")
    return dict(region=bytes(ctx.region), locals=ctx.locals, ptrs=ctx.ptrs, remaps=remaps)

def encode_struct(sname, value, index_of=None):

    ctx = _Ctx(index_of)
    ctx.region = bytearray(STRUCTS[sname][0])
    deferred = []
    _write_inline(ctx, ("struct", sname), 0, value, None, None, None, deferred, None)
    if deferred:
        raise ValueError(f"{sname}: out-of-line data in a struct element")
    return dict(bytes=bytes(ctx.region), ptrs=ctx.ptrs,
                remaps=[(off, kind, name) for off, (kind, name) in sorted(ctx.symbols.items())])

def _remap_places(cls, region, locals_):

    out = []
    for fld in REMAP.get(cls, {}).get("fields", []):
        kind = fld["kind"]
        if not (kind.startswith("event-id") or kind.startswith("variable-index")):
            continue
        off = int(fld["offset"], 16)
        elem = fld["element"]
        if elem and elem.startswith("array @"):
            m = re.match(r"array @0x([0-9a-f]+), stride 0x([0-9a-f]+)", elem)
            arr, stride = int(m[1], 16), int(m[2], 16)
            size = struct.unpack_from("<i", region, arr + 8)[0]
            if size > 0:
                block = locals_[arr]
                out += [block + i * stride + off for i in range(size)]
        else:
            out.append(off)
    return out

def decode_region(cls, region, locals_, ptrs):

    from hkxpack import Packfile, Ref

    pf = Packfile.__new__(Packfile)
    pf.d = bytes(region)
    pf.S = 0
    pf.local = dict(locals_)
    tokens = {}
    pf.glob = {}
    for src, target in ptrs:
        tokens.setdefault(target, len(tokens) + 1)
        pf.glob[src] = tokens[target]
    pf.objects = {0: cls}
    pf.shift = 0
    out = pf.decode(0)
    back = {v: k for k, v in tokens.items()}

    def conv(x):
        if isinstance(x, Ref):
            return ("ptr", back[int(x)])
        if isinstance(x, dict):
            return {k: conv(v) for k, v in x.items()}
        if isinstance(x, list):
            return [conv(v) for v in x]
        return x
    return conv(out)
