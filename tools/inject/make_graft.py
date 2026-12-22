# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Saruzoru

import json
import re
import struct
import sys
from collections import OrderedDict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from graphdiff import Graph, _shape, is_named, match_graphs
from hkxpack import LAYOUTS
import hkxencode
import vpc_jump_lean as vjl

REMAP = json.loads((Path(__file__).parent / "remap.json").read_text())
SMALL = {"hkbBlendingTransitionEffect", "hkbVariableBindingSet", "hkbStateMachineEventPropertyArray",
         "hkbExpressionCondition", "hkbBoneWeightArray", "hkbClipTriggerArray", "hkbStringEventPayload",
         "hkbExpressionDataArray", "hkbStateMachineTransitionInfoArray"}
FUNCS = {"sind", "cosd", "tand", "asind", "acosd", "atand", "sin", "cos", "tan", "asin", "acos", "atan", "sqrt",
         "pow", "abs", "min", "max", "clamp", "floor", "ceil", "round", "sign", "lerp", "exp", "log", "true", "false",
         "rand01", "rand", "and", "or", "not"}

V_OBJ, V_ANCHOR, V_NULL = 0, 1, 2
OP_SETPTR, OP_ARRAY_REPLACE, OP_ARRAY_APPEND, OP_SETBYTES, OP_TRANS_REPLACE, OP_TRANS_REMOVE = 1, 2, 3, 4, 5, 6
SK_EVENT, SK_VAR, SK_NODE, SK_PROP = 0, 1, 2, 3
R_EVENT, R_VAR, R_PROP = 0, 1, 2
WARNINGS = []

EXPR_EDITS = [("fJumpUpperBodyBlend =", "IsAttackReady||", "(IsAttackReady*(1 - (iRightHandType == 7)))||")]
EXPR_EDITED = []

def edit_expressions(region, locals_, desc, key):
    out = []
    for src, dst in locals_:
        if 0 <= dst < len(region):
            z = region.find(b"\0", dst)
            try:
                text = region[dst:z].decode("ascii") if z > dst else None
            except UnicodeDecodeError:
                text = None
            if text is not None:
                new = text
                for prefix, old, rep in EXPR_EDITS:
                    if new.startswith(prefix) and rep not in new:
                        new = new.replace(old, rep)
                if new != text:
                    while len(region) % 16:
                        region.append(0)
                    nd = len(region)
                    region += new.encode("ascii") + b"\0"
                    while len(region) % 16:
                        region.append(0)
                    EXPR_EDITED.append(f"{key} {desc}: {text!r} -> {new!r}")
                    out.append((src, nd))
                    continue
        out.append((src, dst))
    return out

def member_offset(cls, member):
    for n, _, off in LAYOUTS[cls][1]:
        if n == member:
            return off
    raise KeyError(f"{cls}.{member}")

class Writer:
    def __init__(self):
        self.b = bytearray()

    def u8(self, v): self.b += struct.pack("<B", v)
    def u16(self, v): self.b += struct.pack("<H", v)
    def u32(self, v): self.b += struct.pack("<I", v & 0xFFFFFFFF)
    def i32(self, v): self.b += struct.pack("<i", v)
    def raw(self, data): self.b += data

    def str(self, s):
        e = s.encode("latin1")
        self.u16(len(e))
        self.b += e

    def blob(self, data):
        self.u32(len(data))
        self.b += data

class Feature:

    def __init__(self, name, skip_if=(), requires_skipped="", requires_applied=""):
        self.name = name
        self.skip_if = list(skip_if)
        self.requires_skipped = requires_skipped
        self.requires_applied = requires_applied
        self.index = {}
        self.externals = {}
        self.events = OrderedDict()
        self.variables = OrderedDict()
        self.props = OrderedDict()
        self.anims = []
        self.anchors = []
        self.objects = []
        self.ops = []

class FileBuilder:
    def __init__(self, path_key, vanilla, vpc, match=True):

        self.key = path_key
        self.V = Graph(str(vanilla))
        self.M = Graph(str(vpc))
        if match:
            self.match, self.rev = match_graphs(self.V, self.M)
            self.new = {o for o in self.M.cls if o not in self.rev}
        self.features = []

        self.mvars, self.mprops = self._var_table(self.M)
        self.mevents = self._event_table(self.M)

        self.vvars, self.vprops = self._var_table(self.V)
        self.vevents = self._event_table(self.V)

    @staticmethod
    def _var_table(G):
        gd = next(o for o, c in G.cls.items() if c == "hkbBehaviorGraphData")
        d = G.val[gd]
        vs = G.val[d["variableInitialValues"]]
        out = OrderedDict()
        for i, name in enumerate(G.variables):
            info = d["variableInfos"][i]
            word = vs["wordVariableValues"][i]["value"]
            out[name] = (info["type"], info["role"]["role"], info["role"]["flags"], word)
        props = OrderedDict()
        for i, name in enumerate(G.props):
            info = d["characterPropertyInfos"][i]
            props[name] = (info["type"], info["role"]["role"], info["role"]["flags"], 0)
        return out, props

    @staticmethod
    def _event_table(G):
        gd = next(o for o, c in G.cls.items() if c == "hkbBehaviorGraphData")
        d = G.val[gd]
        return OrderedDict((name, d["eventInfos"][i]["flags"]) for i, name in enumerate(G.events))

    def node_anchor(self, f, v):

        V = self.V
        cls = V.cls[v]
        if is_named(cls):
            same = [o for o, c in V.cls.items() if c == cls and V.name(o) == V.name(v)]
            if len(same) == 1:
                return self.add_anchor(f, ("node", cls, V.name(v), ()))

        for owner, slot in V.parents.get(v, []):
            if V.cls[owner] == "hkbStateMachineStateInfo" and slot == ("generator",):
                sm = self.state_owner(V, owner)
                if sm is not None:
                    return self.add_anchor(f, ("state", V.name(sm), V.name(owner), V.val[owner]["stateId"], (0x58,)))
        return None

    @staticmethod
    def state_owner(G, state):
        for owner, slot in G.parents.get(state, []):
            if G.cls[owner] == "hkbStateMachine" and slot and slot[0] == "states":
                same = [o for o, c in G.cls.items() if c == "hkbStateMachine" and G.name(o) == G.name(owner)]
                if len(same) == 1:
                    return owner
        return None

    def anchor_class(self, key):

        V = self.V
        if key[0] == "state":
            return "" if key[4] else "hkbStateMachineStateInfo"
        v = next(o for o, c in V.cls.items() if c == key[1] and V.name(o) == key[2])
        for d in key[3]:
            v = V.pf.glob.get(v + d, V.pf.local.get(v + d))
        return V.cls[v]

    @staticmethod
    def add_anchor(f, key):
        if key not in f.anchors:
            f.anchors.append(key)
        return f.anchors.index(key)

    def copy_closure(self, f, roots, preferred=None, trims=None):

        M = self.M
        preferred = preferred or {}
        trims = trims or {}
        index, externals = f.index, f.externals
        order = []
        queue = list(roots)
        while queue:
            o = queue.pop(0)
            if o in index:
                continue
            index[o] = len(f.objects) + len(order)
            order.append(o)
            for slot, t in self.slots_after_trim(o, trims):
                if t in index or t in externals:
                    continue
                if t in self.new or M.cls[t] in SMALL:
                    queue.append(t)
                    continue
                v = self.rev[t]
                if v not in preferred and all(p in self.new for p, _ in M.parents.get(t, [])) and \
                        _shape(self.V.semobj(v)) != _shape(M.semobj(t)):

                    queue.append(t)
                    continue
                a = preferred.get(v)
                if a is None:
                    a = self.node_anchor(f, v)
                if a is None:
                    raise RuntimeError(f"{self.key}: no anchor for {self.V.desc(v)} (used by {M.desc(o)})")
                externals[t] = a
        for o in order:
            f.objects.append(self.object_record(f, o, index, externals, trims))
        return index

    def slots_after_trim(self, o, trims):
        M = self.M
        keep = trims.get((M.cls[o], M.name(o)))
        out = []
        for slot, t in M.slots(o):
            if keep is not None and slot[0] == keep[0] and M.name(t) not in keep[1]:
                continue
            out.append((slot, t))
        return out

    def object_record(self, f, o, index, externals, trims):
        M = self.M
        pf = M.pf
        S = pf.S
        end = pf.extent[o]
        region = bytearray(pf.d[S + o:S + end])
        locals_ = [(src - o, dst - o) for src, dst in pf.local.items() if o <= src < end]
        ptrs = []
        for src, dst in pf.glob.items():
            if not (o <= src < end):
                continue
            if dst in index:
                ptrs.append([src - o, V_OBJ, index[dst]])
            elif dst in externals:
                ptrs.append([src - o, V_ANCHOR, externals[dst]])
            else:
                ptrs.append([src - o, V_NULL, 0])

        keep = trims.get((M.cls[o], M.name(o)))
        if keep is not None:
            arr_off = member_offset(M.cls[o], keep[0])
            block = pf.local[o + arr_off] - o
            size = struct.unpack_from("<i", region, arr_off + 8)[0]
            kept = []
            for i in range(size):
                p = next(pp for pp in ptrs if pp[0] == block + 8 * i)
                if p[1] != V_NULL:
                    kept.append(p)
            for p in [pp for pp in ptrs if block <= pp[0] < block + 8 * size]:
                ptrs.remove(p)
            for i, p in enumerate(kept):
                ptrs.append([block + 8 * i, p[1], p[2]])
            for i in range(len(kept), size):
                struct.pack_into("<Q", region, block + 8 * i, 0)
            struct.pack_into("<i", region, arr_off + 8, len(kept))
            struct.pack_into("<I", region, arr_off + 12, len(kept) | 0x80000000)
        if any(p[1] == V_NULL for p in ptrs):
            raise RuntimeError(f"{self.key}: dangling pointer in {M.desc(o)}")
        for p in ptrs:
            struct.pack_into("<Q", region, p[0], 0)
        for src, _ in locals_:
            struct.pack_into("<Q", region, src, 0)
        if M.cls[o] == "hkbExpressionDataArray":
            locals_ = edit_expressions(region, locals_, M.desc(o), self.key)
        remaps = self.remaps(f, o, region)
        self.expression_names(f, o)
        return dict(cls=M.cls[o], sig=pf.signatures[M.cls[o]], region=bytes(region), locals=locals_, ptrs=ptrs,
                    remaps=remaps, desc=M.desc(o))

    def remaps(self, f, o, region):
        M = self.M
        pf = M.pf
        cls = M.cls[o]
        out = []
        for fld in REMAP.get(cls, {}).get("fields", []):
            kind = fld["kind"]
            if not (kind.startswith("event-id") or kind.startswith("variable-index")):
                continue
            off = int(fld["offset"], 16)
            elem = fld["element"]
            places = []
            if elem and elem.startswith("array @"):
                m = re.match(r"array @0x([0-9a-f]+), stride 0x([0-9a-f]+)", elem)
                arr, stride = int(m[1], 16), int(m[2], 16)
                size = struct.unpack_from("<i", region, arr + 8)[0]
                if size > 0:
                    block = pf.local[o + arr] - o
                    places = [block + i * stride + off for i in range(size)]
                    bind_type = [block + i * stride + 0x21 for i in range(size)]
            else:
                places = [off]
                bind_type = [None]
            for k, p in enumerate(places):
                value = struct.unpack_from("<i", region, p)[0]
                if value < 0:
                    continue
                if kind.startswith("event-id"):
                    name = M.events[value]
                    f.events.setdefault(name, self.mevents[name])
                    out.append((p, R_EVENT, name))
                elif kind.startswith("variable-index (bindingType"):
                    if region[bind_type[k]] == 1:
                        name = M.props[value]
                        f.props.setdefault(name, self.mprops[name])
                        out.append((p, R_PROP, name))
                    else:
                        name = M.variables[value]
                        f.variables.setdefault(name, self.mvars[name])
                        out.append((p, R_VAR, name))
                else:
                    name = M.variables[value]
                    f.variables.setdefault(name, self.mvars[name])
                    out.append((p, R_VAR, name))
        return out

    def expression_names(self, f, o):
        M = self.M
        cls = M.cls[o]
        texts = []
        if cls == "hkbExpressionCondition":
            texts.append(M.val[o]["expression"])
        elif cls == "hkbExpressionDataArray":
            texts += [e["expression"] for e in M.val[o]["expressionsData"]]

        for prefix, old, rep in EXPR_EDITS:
            texts += [t.replace(old, rep) for t in list(texts) if t and t.startswith(prefix)]
        for t in texts:
            for ident in re.findall(r"[A-Za-z_][A-Za-z0-9_]*", t or ""):
                if ident.lower() in FUNCS:
                    continue
                if ident in self.mvars:
                    f.variables.setdefault(ident, self.mvars[ident])
                elif ident in self.mevents:
                    f.events.setdefault(ident, self.mevents[ident])
                elif ident in self.mprops:
                    f.props.setdefault(ident, self.mprops[ident])
                else:

                    msg = f"{self.key}: '{ident}' in {M.desc(o)} is no variable, event or property (as in 1.1.1)"
                    if msg not in WARNINGS:
                        WARNINGS.append(msg)

    def m_named(self, cls, name):
        found = [o for o, c in self.M.cls.items() if c == cls and self.M.name(o) == name]
        if len(found) != 1:
            raise RuntimeError(f"{self.key}: {cls} '{name}' found {len(found)}x in the 1.1.1 file")
        return found[0]

    def v_named(self, cls, name):
        found = [o for o, c in self.V.cls.items() if c == cls and self.V.name(o) == name]
        if len(found) != 1:
            raise RuntimeError(f"{self.key}: {cls} '{name}' found {len(found)}x in vanilla")
        return found[0]

    def m_state(self, sm_name, state_name, state_id):
        sm = self.m_named("hkbStateMachine", sm_name)
        for s in self.M.val[sm]["states"]:
            if self.M.name(s) == state_name and self.M.val[s]["stateId"] == state_id:
                return s
        raise RuntimeError(f"{self.key}: state {sm_name}/{state_name}")

    def v_state(self, sm_name, state_name, state_id):
        sm = self.v_named("hkbStateMachine", sm_name)
        for s in self.V.val[sm]["states"]:
            if self.V.name(s) == state_name and self.V.val[s]["stateId"] == state_id:
                return s
        raise RuntimeError(f"{self.key}: vanilla state {sm_name}/{state_name}")

def write_value(w, v):
    w.u8(v[0])
    w.u32(v[1])

def write_file(w, fb):
    w.str(fb.key)
    w.u32(len(fb.features))
    for f in fb.features:
        w.str(f.name)
        w.str(f.requires_applied)
        w.str(f.requires_skipped)
        w.u32(len(f.skip_if))
        for entry in f.skip_if:
            kind, name = entry[0], entry[-1]
            w.u8(kind)
            w.str(entry[1] if kind == SK_NODE else "")
            w.str(name)
        w.u32(len(f.events))
        for name, flags in f.events.items():
            w.str(name)
            w.u32(flags)
        for table in (f.variables, f.props):
            w.u32(len(table))
            for name, (vtype, role, rflags, word) in table.items():
                if vtype not in (0, 1, 2, 3, 4):
                    raise RuntimeError(f"{fb.key}: variable {name} has type {vtype} (not a word variable)")
                w.str(name)
                w.u8(vtype)
                w.u16(role)
                w.u16(rflags)
                w.i32(word)
        w.u32(len(f.anims))
        for a in f.anims:
            w.str(a)
        w.u32(len(f.anchors))
        for a in f.anchors:
            if a[0] == "node":
                w.u8(0)
                w.str(a[1])
                w.str(a[2])
                derefs = a[3]
            else:
                w.u8(1)
                w.str(a[1])
                w.str(a[2])
                w.i32(a[3])
                derefs = a[4]
            w.u8(len(derefs))
            for d in derefs:
                w.u32(d)
            w.str(fb.anchor_class(a))
        w.u32(len(f.objects))
        for ob in f.objects:
            w.str(ob["cls"])
            w.u32(ob["sig"])
            w.blob(ob["region"])
            w.u32(len(ob["locals"]))
            for src, dst in ob["locals"]:
                w.u32(src)
                w.u32(dst)
            w.u32(len(ob["ptrs"]))
            for src, kind, idx in ob["ptrs"]:
                w.u32(src)
                w.u8(kind)
                w.u32(idx)
            w.u32(len(ob["remaps"]))
            for off, kind, name in ob["remaps"]:
                w.u32(off)
                w.u8(kind)
                w.str(name)
        w.u32(len(f.ops))
        for kind, p in f.ops:
            w.u8(kind)
            if kind == OP_SETPTR:
                w.u32(p["anchor"]); w.u32(p["field"]); write_value(w, p["value"])
                mode, ecls, ename = p.get("expect") or (0, "", "")
                w.u8(mode); w.str(ecls); w.str(ename)
            elif kind == OP_ARRAY_REPLACE:
                w.u32(p["anchor"]); w.u32(p["field"]); w.u32(p["old"]); write_value(w, p["value"])
            elif kind == OP_ARRAY_APPEND:
                w.u32(p["anchor"]); w.u32(p["field"]); write_value(w, p["value"])
            elif kind == OP_SETBYTES:
                w.u32(p["anchor"]); w.u32(p["field"]); w.u32(len(p["new"])); w.raw(p["new"]); w.raw(p["old"])
            elif kind in (OP_TRANS_REPLACE, OP_TRANS_REMOVE):
                w.u32(p["anchor"])
                w.str(p["key"][0]); w.i32(p["key"][1]); w.i32(p["key"][2]); w.i32(p["key"][3])
                if kind == OP_TRANS_REPLACE:
                    w.raw(p["element"])
                    w.u32(len(p["ptrs"]))
                    for off, v in p["ptrs"]:
                        w.u32(off); write_value(w, v)
                    w.u32(len(p["remaps"]))
                    for off, rk, name in p["remaps"]:
                        w.u32(off); w.u8(rk); w.str(name)
                    w.u32(p["sm"]); w.str(p["toState"])
            else:
                raise ValueError(kind)

HOLD_SKIP = [(SK_EVENT, "JLHA_HoldStart")]
HOLD_EVENTS = ["JLHA_HoldEnd", "JLHA_HoldStart", "JLHA_ReleaseRight", "JLHA_ReleaseLeft"]
JUMP_SKIP = [(SK_NODE, "hkbStateMachine", "Root_JumpBlend"), (SK_VAR, "fJumpUpperBodyBlend")]
LEAN_SKIP = [(SK_NODE, "hkbModifierList", "Lean_ModList"), (SK_VAR, "fLeanCurrent_AccelerationX"), (SK_VAR, "TDM_Roll"),
             (SK_VAR, "fVPC_MaxLeanAngle")]
LEAN_KEEP_3P = ["Lean_EEM", "Lean_AccX_COM_TwistMod", "Lean_AccX_Spine_TwistMod", "Lean_AccX_Head_TwistMod",
                "Lean_AccY_COM_TwistMod", "Lean_AccY_Spine_TwistMod", "Lean_AccY_Head_TwistMod"]
LEAN_KEEP_1P = ["Lean_EEM", "Lean_Turning_Root_TwistMod", "Lean_Turning_LookNode_TwistMod", "Lean_Turning_Head_TwistMod",
                "Lean_AccX_Root_TwistMod", "Lean_AccX_LookNode_TwistMod", "Lean_AccX_Camera_TwistMod",
                "Lean_AccY_Root_TwistMod", "Lean_AccY_LookNode_TwistMod", "Lean_AccY_Camera_TwistMod",
                "RandomNoise_Camera_X_TwistMod", "RandomNoise_Camera_Y_TwistMod"]
JUMP_EVENTS_3P = ["JumpDirectionalStart", "JumpStandingStart", "JumpFall", "JumpFallDirectional", "JumpLand",
                  "JumpLandDirectional"]

def symbols_feature(fb, variables):
    f = Feature("hold symbols", HOLD_SKIP)
    for e in HOLD_EVENTS:
        f.events[e] = fb.mevents[e]
    for v in variables:
        f.variables[v] = fb.mvars[v]
    return f

def hold_feature(fb, spec_edits):

    f = Feature("hold attack", HOLD_SKIP)
    for e in HOLD_EVENTS:
        f.events[e] = fb.mevents[e]
    roots, ops, preferred = [], [], {}
    for e in spec_edits:
        if "hold-attack" not in e["features"]:
            continue
        a = e["anchor"]
        if a["cls"] != "hkbStateMachineStateInfo" or [c["path"] for c in e["edits"]] != [["generator"]]:
            continue
        ms = fb.m_state(a["stateMachine"], a["name"], a["stateId"])
        vs = fb.v_state(a["stateMachine"], a["name"], a["stateId"])
        new_root = fb.M.val[ms]["generator"]
        old_v = fb.V.val[vs]["generator"]
        anchor = fb.add_anchor(f, ("state", a["stateMachine"], a["name"], a["stateId"], ()))
        old_anchor = fb.add_anchor(f, ("state", a["stateMachine"], a["name"], a["stateId"], (0x58,)))
        preferred[old_v] = old_anchor
        roots.append(new_root)
        ops.append((new_root, anchor, old_v))
    index = fb.copy_closure(f, roots, preferred)
    for new_root, anchor, old_v in ops:

        wraps = old_v in fb.match and fb.match[old_v] in {t for o in index for _, t in fb.M.slots(o)}

        expect = None if wraps else (1, fb.V.cls[old_v], fb.V.name(old_v) or "")
        f.ops.append((OP_SETPTR, dict(anchor=anchor, field=0x58, value=(V_OBJ, index[new_root]), expect=expect)))
    for name in ("fJLHA_MoveInput", "fVPC_HoldDirection"):
        if name in fb.mvars:
            f.variables.setdefault(name, fb.mvars[name])
    return f

def jump_feature(fb, first_person):
    f = Feature("jump layer", JUMP_SKIP)
    root_sm = fb.v_named("hkbStateMachine", "RootBehaviorGraph")
    a_root = fb.node_anchor(f, root_sm)
    roots = [fb.m_named("hkbStateMachine", "Root_JumpBlend")]
    if not first_person:
        roots.append(fb.m_named("BSIsActiveModifier", "IsLanding_IAM"))
    index = fb.copy_closure(f, roots, {root_sm: a_root})
    for name in ("bIsLanding", "fJumpUpperBodyBlend"):
        if name in fb.mvars:
            f.variables.setdefault(name, fb.mvars[name])
    jb = (V_OBJ, index[roots[0]])
    for name in ("1st3rdPerson_MSG", "Crossbow1st3rdPerson_MSG"):
        a = fb.add_anchor(f, ("node", "hkbManualSelectorGenerator", name, ()))
        f.ops.append((OP_ARRAY_REPLACE, dict(anchor=a, field=member_offset("hkbManualSelectorGenerator", "generators"),
                                             old=a_root, value=jb)))
    for cls, name in (("BSOffsetAnimationGenerator", "WeaponAdjustment_OffsetAnimationGen"),
                      ("BSBoneSwitchGenerator", "BSBoneSwitchGenerator00")):
        a = fb.add_anchor(f, ("node", cls, name, ()))
        f.ops.append((OP_SETPTR, dict(anchor=a, field=member_offset(cls, "pDefaultGenerator"), value=jb,
                                      expect=(2, "hkbStateMachine", "RootBehaviorGraph"))))
    sm_wild = fb.add_anchor(f, ("node", "hkbStateMachine", "RootBehaviorGraph", (member_offset("hkbStateMachine", "wildcardTransitions"),)))
    V, M = fb.V, fb.M
    vw = V.val[V.val[root_sm]["wildcardTransitions"]]["transitions"]
    m_root = fb.m_named("hkbStateMachine", "RootBehaviorGraph")
    m_arr = M.val[m_root]["wildcardTransitions"]
    mw = M.val[m_arr]["transitions"]
    m_block = M.pf.local[m_arr + 0x10]
    if not first_person:

        a = fb.add_anchor(f, ("node", "hkbModifierGenerator", "JumpLand_MG", (member_offset("hkbModifierGenerator", "modifier"),)))
        f.ops.append((OP_ARRAY_APPEND, dict(anchor=a, field=member_offset("hkbModifierList", "modifiers"),
                                            value=(V_OBJ, index[roots[1]]))))

        for name in ("JumpBlendTransitionEffect", "JumpFallBlend", "JumpLandBlend", "JumpLandDirectionalBlend"):
            v = fb.v_named("hkbBlendingTransitionEffect", name)
            m = fb.match[v]
            a = fb.add_anchor(f, ("node", "hkbBlendingTransitionEffect", name, ()))
            for member in ("selfTransitionMode", "eventMode"):
                off = member_offset("hkbBlendingTransitionEffect", member)
                old = V.pf.d[V.pf.S + v + off:V.pf.S + v + off + 1]
                new = M.pf.d[M.pf.S + m + off:M.pf.S + m + off + 1]
                if old != new:
                    f.ops.append((OP_SETBYTES, dict(anchor=a, field=off, new=new, old=old)))

        m_states = {M.val[s]["stateId"]: M.name(s) for s in M.val[m_root]["states"]}
        for ev in JUMP_EVENTS_3P:
            vt = [t for t in vw if V.ev(t["eventId"]) == ev]
            mi = [i for i, t in enumerate(mw) if M.ev(t["eventId"]) == ev]
            if len(vt) != 1 or len(mi) != 1:
                raise RuntimeError(f"jump transition {ev}: {len(vt)} vanilla / {len(mi)} 1.1.1")
            vt, i = vt[0], mi[0]
            el = m_block + i * 0x48
            element = bytearray(M.pf.d[M.pf.S + el:M.pf.S + el + 0x48])
            ptrs = []
            for off in (0x20, 0x28):
                dst = M.pf.glob.get(el + off)
                struct.pack_into("<Q", element, off, 0)
                if dst is None:
                    continue
                if dst not in index:
                    fb.copy_closure(f, [dst])
                ptrs.append((off, (V_OBJ, index[dst])))
            remaps = []
            for off in (0x00, 0x04, 0x10, 0x14, 0x30):
                val = struct.unpack_from("<i", element, off)[0]
                if val >= 0:
                    name = M.events[val]
                    f.events.setdefault(name, fb.mevents[name])
                    remaps.append((off, R_EVENT, name))
            key = (ev, vt["toStateId"], vt["fromNestedStateId"], vt["toNestedStateId"])
            to_state = m_states[mw[i]["toStateId"]]
            f.ops.append((OP_TRANS_REPLACE, dict(anchor=sm_wild, key=key, element=bytes(element), ptrs=ptrs,
                                                 remaps=remaps, sm=a_root, toState=to_state)))
    else:

        m_keys = {(M.ev(t["eventId"]), t["toStateId"], t["fromNestedStateId"], t["toNestedStateId"]) for t in mw}
        for t in vw:
            key = (V.ev(t["eventId"]), t["toStateId"], t["fromNestedStateId"], t["toNestedStateId"])
            if key not in m_keys:
                f.ops.append((OP_TRANS_REMOVE, dict(anchor=sm_wild, key=key)))
    return f, index

def lean_feature(fb, first_person, name="lean", only_eem=False):
    if only_eem:

        f = Feature(name, [(SK_NODE, "hkbEvaluateExpressionModifier", "Lean_EEM"),
                           (SK_NODE, "hkbEvaluateExpressionModifier", "VPC_JumpTiming")], requires_skipped="lean",
                    requires_applied="jump layer")
    else:
        f = Feature(name, LEAN_SKIP)
    keep = LEAN_KEEP_1P if first_person else LEAN_KEEP_3P
    if only_eem:
        roots = [fb.m_named("hkbEvaluateExpressionModifier", "Lean_EEM")]
        index = fb.copy_closure(f, roots)
    else:
        roots = [fb.m_named("hkbModifierList", "Lean_ModList")]
        index = fb.copy_closure(f, roots, trims={("hkbModifierList", "Lean_ModList"): ("modifiers", keep)})
    a = fb.add_anchor(f, ("node", "hkbModifierList", "RootModifierList", ()))
    f.ops.append((OP_ARRAY_APPEND, dict(anchor=a, field=member_offset("hkbModifierList", "modifiers"),
                                        value=(V_OBJ, index[roots[0]]))))
    if not first_person and not only_eem:
        for v in ("fVPC_MaxLeanAngle", "bVPC_HeadCounterLean", "fVPC_LeanSide", "fVPC_LeanForward", "fVPC_LeanScale"):
            f.variables.setdefault(v, fb.mvars[v])
    return f

OWN_JUMP_SKIP = JUMP_SKIP + [(SK_NODE, "hkbStateMachine", vjl.NAME_JUMP_LAYER)]
OWN_LEAN_SKIP = LEAN_SKIP + [(SK_NODE, "hkbModifierList", vjl.NAME_LEAN_LIST),
                             (SK_NODE, "hkbEvaluateExpressionModifier", vjl.NAME_LEAN_EXPR)]

OWN_TIMING_SKIP = [(SK_NODE, "hkbEvaluateExpressionModifier", vjl.NAME_JUMP_TIMING),
                   (SK_NODE, "hkbModifierList", vjl.NAME_LEAN_LIST),
                   (SK_NODE, "hkbEvaluateExpressionModifier", vjl.NAME_LEAN_EXPR)]

def own_symbol(fb, f, kind, name):

    if kind == R_EVENT:
        if name not in fb.vevents:
            raise RuntimeError(f"{fb.key}: event '{name}' is not in vanilla")
        f.events.setdefault(name, fb.vevents[name])
    elif kind == R_VAR:
        info = vjl.VARIABLES.get(name) or fb.vvars.get(name)
        if info is None:
            raise RuntimeError(f"{fb.key}: variable '{name}' is neither VPC's nor vanilla")
        f.variables.setdefault(name, info)
    else:
        f.props.setdefault(name, fb.vprops[name])

def own_index_of(fb):

    tables = {R_EVENT: list(fb.vevents), R_VAR: list(fb.vvars), R_PROP: list(fb.vprops)}

    def f(kind, name):
        t = tables[kind]
        return t.index(name) if name in t else 0
    return f

def own_value(f, index, x):
    if isinstance(x, vjl.Node):
        return (V_OBJ, index[x])
    if isinstance(x, vjl.Anchor):
        return (V_ANCHOR, FileBuilder.add_anchor(f, x.key))
    raise TypeError(x)

def own_objects(fb, f, roots):

    index, order, queue = {}, [], list(roots)

    def targets(t, v):
        if v is None:
            return []
        if t == "ptr":
            return [v]
        if isinstance(t, tuple) and t[0] == "arr":
            return [x for e in v for x in targets(t[1], e)]
        if isinstance(t, tuple) and t[0] == "struct":
            return [x for n, mt, _ in hkxencode.STRUCTS[t[1]][1] for x in targets(mt, v[n])]
        return []
    while queue:
        n = queue.pop(0)
        if not isinstance(n, vjl.Node) or n in index:
            continue
        index[n] = len(f.objects) + len(order)
        order.append(n)
        for name, t, _ in LAYOUTS[n.cls][1]:
            queue += targets(t, n.values[name])
    idx_of = own_index_of(fb)
    for n in order:
        rec = hkxencode.encode(n.cls, n.values, idx_of)
        for _, kind, name in rec["remaps"]:
            own_symbol(fb, f, kind, name)
        texts = []
        if n.cls == "hkbExpressionCondition":
            texts.append(n.values["expression"])
        elif n.cls == "hkbExpressionDataArray":
            texts += [e["expression"] for e in n.values["expressionsData"]]
        for t in texts:
            for ident in re.findall(r"[A-Za-z_][A-Za-z0-9_]*", t):
                if ident.lower() not in FUNCS:
                    own_symbol(fb, f, R_VAR, ident)
        desc = f"{n.cls}('{n.values.get('name')}')" if n.values.get("name") else n.cls
        f.objects.append(dict(cls=n.cls, sig=fb.V.pf.signatures[n.cls], region=rec["region"], locals=rec["locals"],
                              ptrs=[[src, *own_value(f, index, t)] for src, t in rec["ptrs"]],
                              remaps=rec["remaps"], desc=desc))
    return index

def own_jump_feature(fb, first_person):
    d = vjl.jump_layer(first_person)
    f = Feature("jump layer", OWN_JUMP_SKIP)
    a_root = fb.add_anchor(f, ("node", "hkbStateMachine", "RootBehaviorGraph", ()))
    roots = [d["layer"]] + ([d["landing"]] if d["landing"] else [])
    extra = [x for *_, t, _ in d["replace"] for x in (t["transition"], t["condition"]) if x is not None]
    index = own_objects(fb, f, roots + extra)
    for name in ("bIsLanding", "fJumpUpperBodyBlend"):
        own_symbol(fb, f, R_VAR, name)
    layer = (V_OBJ, index[d["layer"]])
    for name in ("1st3rdPerson_MSG", "Crossbow1st3rdPerson_MSG"):
        a = fb.add_anchor(f, ("node", "hkbManualSelectorGenerator", name, ()))
        f.ops.append((OP_ARRAY_REPLACE, dict(anchor=a, field=member_offset("hkbManualSelectorGenerator", "generators"),
                                             old=a_root, value=layer)))
    for cls, name in (("BSOffsetAnimationGenerator", "WeaponAdjustment_OffsetAnimationGen"),
                      ("BSBoneSwitchGenerator", "BSBoneSwitchGenerator00")):
        a = fb.add_anchor(f, ("node", cls, name, ()))
        f.ops.append((OP_SETPTR, dict(anchor=a, field=member_offset(cls, "pDefaultGenerator"), value=layer,
                                      expect=(2, "hkbStateMachine", "RootBehaviorGraph"))))
    sm_wild = fb.add_anchor(f, ("node", "hkbStateMachine", "RootBehaviorGraph",
                                (member_offset("hkbStateMachine", "wildcardTransitions"),)))
    if d["landing"] is not None:
        a = fb.add_anchor(f, ("node", "hkbModifierGenerator", "JumpLand_MG", (member_offset("hkbModifierGenerator", "modifier"),)))
        f.ops.append((OP_ARRAY_APPEND, dict(anchor=a, field=member_offset("hkbModifierList", "modifiers"),
                                            value=(V_OBJ, index[d["landing"]]))))
    V = fb.V
    for name, member, value in d["effect_edits"]:
        v = fb.v_named("hkbBlendingTransitionEffect", name)
        off = member_offset("hkbBlendingTransitionEffect", member)
        old = V.pf.d[V.pf.S + v + off:V.pf.S + v + off + 1]
        new = struct.pack("<b", value)
        if old != new:
            a = fb.add_anchor(f, ("node", "hkbBlendingTransitionEffect", name, ()))
            f.ops.append((OP_SETBYTES, dict(anchor=a, field=off, new=new, old=old)))
    for ev, to, fn, tn, t, to_state in d["replace"]:
        el = hkxencode.encode_struct("hkbStateMachineTransitionInfo", t, own_index_of(fb))
        for _, kind, name in el["remaps"]:
            own_symbol(fb, f, kind, name)
        f.ops.append((OP_TRANS_REPLACE, dict(anchor=sm_wild, key=(ev, to, fn, tn), element=el["bytes"],
                                             ptrs=[(src, own_value(f, index, x)) for src, x in el["ptrs"]],
                                             remaps=el["remaps"], sm=a_root, toState=to_state)))
    for key in d["remove"]:
        f.ops.append((OP_TRANS_REMOVE, dict(anchor=sm_wild, key=key)))
    return f

def own_lean_feature(fb, first_person):
    f = Feature("lean", OWN_LEAN_SKIP)
    root = vjl.lean(first_person)
    index = own_objects(fb, f, [root])
    a = fb.add_anchor(f, ("node", "hkbModifierList", "RootModifierList", ()))
    f.ops.append((OP_ARRAY_APPEND, dict(anchor=a, field=member_offset("hkbModifierList", "modifiers"),
                                        value=(V_OBJ, index[root]))))
    if not first_person:
        for v in ("fVPC_MaxLeanAngle", "bVPC_HeadCounterLean", "fVPC_LeanSide", "fVPC_LeanForward", "fVPC_LeanScale"):
            own_symbol(fb, f, R_VAR, v)
    return f

def own_timing_feature(fb, first_person):
    f = Feature("jump timing (without the lean)", OWN_TIMING_SKIP, requires_skipped="lean",
                requires_applied="jump layer")
    root = vjl.timing(first_person)
    index = own_objects(fb, f, [root])
    a = fb.add_anchor(f, ("node", "hkbModifierList", "RootModifierList", ()))
    f.ops.append((OP_ARRAY_APPEND, dict(anchor=a, field=member_offset("hkbModifierList", "modifiers"),
                                        value=(V_OBJ, index[root]))))
    return f

def character_feature(vpath, mpath, key):
    from hkxpack import Packfile
    V, M = Packfile.load(str(vpath)), Packfile.load(str(mpath))
    vs = V.decode(V.find("hkbCharacterStringData")[0])["animationNames"]
    ms = M.decode(M.find("hkbCharacterStringData")[0])["animationNames"]
    added = [a for a in ms if a not in vs]
    f = Feature("hold attack animations")
    f.anims = added
    return f, added

def main(argv):
    van, vpc, out = Path(argv[1]), Path(argv[2]), Path(argv[3])
    report_path = Path(argv[argv.index("--report") + 1]) if "--report" in argv else None
    cgo_reference = "--cgo-reference" in argv
    spec = json.loads((Path(__file__).parent / "spec_edits.json").read_text())
    cv = "actors/character"
    builders = []

    def fb_for(key, vrel, mrel):
        return FileBuilder(key, van / vrel, vpc / mrel)

    for fp, key, vrel, mrel, hold_vars in (
            (False, r"meshes\actors\character\behaviors\0_master.hkx", f"{cv}/behaviors/0_master.hkx",
             f"{cv}/Behaviors/0_Master.hkx", ["fJLHA_MoveInput", "fVPC_HoldDirection"]),
            (True, r"meshes\actors\character\_1stperson\behaviors\0_master.hkx", f"{cv}/_1stperson/behaviors/0_master.hkx",
             f"{cv}/_1stperson/Behaviors/0_Master.hkx", ["fJLHA_MoveInput"])):
        if cgo_reference:
            fb = fb_for(key, vrel, mrel)
            fb.features.append(symbols_feature(fb, hold_vars))
            fb.features.append(jump_feature(fb, fp)[0])
            fb.features.append(lean_feature(fb, fp))
            fb.features.append(lean_feature(fb, fp, "jump timing (without the lean)", only_eem=True))
        else:
            fb = FileBuilder(key, van / vrel, vpc / mrel, match=False)
            fb.features.append(symbols_feature(fb, hold_vars))
            fb.features.append(own_jump_feature(fb, fp))
            fb.features.append(own_lean_feature(fb, fp))
            fb.features.append(own_timing_feature(fb, fp))
        builders.append(fb)

    for key, vrel, mrel, sk in ((r"meshes\actors\character\behaviors\1hm_behavior.hkx", f"{cv}/behaviors/1hm_behavior.hkx",
                                 f"{cv}/Behaviors/1hm_behavior.hkx", "1hm_behavior"),
                                (r"meshes\actors\character\_1stperson\behaviors\1hm_behavior.hkx",
                                 f"{cv}/_1stperson/behaviors/1hm_behavior.hkx", f"{cv}/_1stperson/Behaviors/1hm_behavior.hkx",
                                 "_1stperson/1hm_behavior")):
        fb = fb_for(key, vrel, mrel)
        fb.features.append(hold_feature(fb, spec[sk]))
        builders.append(fb)

    w = Writer()
    w.raw(b"VPCG")
    w.u32(1)
    chars = [(r"meshes\actors\character\characters\defaultmale.hkx", f"{cv}/characters/defaultmale.hkx", f"{cv}/Characters/DefaultMale.hkx"),
             (r"meshes\actors\character\characters female\defaultfemale.hkx", f"{cv}/characters female/defaultfemale.hkx",
              f"{cv}/Characters Female/DefaultFemale.hkx"),
             (r"meshes\actors\character\_1stperson\characters\firstperson.hkx", f"{cv}/_1stperson/characters/firstperson.hkx",
              f"{cv}/_1stperson/Characters/FirstPerson.hkx")]
    w.u32(len(builders) + len(chars))
    report = OrderedDict()
    for fb in builders:
        write_file(w, fb)
        report[fb.key] = [dict(feature=f.name, objects=len(f.objects), anchors=len(f.anchors), ops=len(f.ops),
                               events=list(f.events), variables=list(f.variables), props=list(f.props),
                               classes=dict(sorted({c: sum(1 for o in f.objects if o["cls"] == c) for c in {o["cls"] for o in f.objects}}.items())))
                          for f in fb.features]
    for key, vrel, mrel in chars:
        f, added = character_feature(van / vrel, vpc / mrel, key)
        holder = type("H", (), {})()
        holder.key, holder.features = key, [f]
        write_file(w, holder)
        report[key] = [dict(feature=f.name, animations=added)]
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(bytes(w.b))
    if report_path:
        report_path.write_text(json.dumps(report, indent=1))
    print(f"{out}: {len(w.b)} bytes")
    for m in EXPR_EDITED:
        print("  expression edited:", m)
    for m in WARNINGS:
        print("  warning:", m)
    for k, fs in report.items():
        for f in fs:
            print(f"  {k} | {f['feature']}: " + ", ".join(f"{n} {len(v) if isinstance(v, list) else v}" for n, v in f.items()
                                                       if n in ("objects", "anchors", "ops", "events", "variables", "animations")))

if __name__ == "__main__":
    main(sys.argv)
