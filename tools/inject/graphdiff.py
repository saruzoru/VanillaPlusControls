# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Saruzoru

import json
import sys
from collections import Counter, OrderedDict, defaultdict

from hkxpack import ENUMS, FLAGS, LAYOUTS, STRUCTS, Packfile, Ref

EVENT_FIELDS = {
    ("hkbEventProperty", "id"), ("hkbEvent", "id"),
    ("hkbStateMachineTimeInterval", "enterEventId"), ("hkbStateMachineTimeInterval", "exitEventId"),
    ("hkbStateMachineTransitionInfo", "eventId"),
    ("hkbStateMachine", "returnToPreviousStateEventId"), ("hkbStateMachine", "randomTransitionEventId"),
    ("hkbStateMachine", "transitionToNextHigherStateEventId"), ("hkbStateMachine", "transitionToNextLowerStateEventId"),
    ("hkbEventDrivenModifier", "activateEventId"), ("hkbEventDrivenModifier", "deactivateEventId"),
    ("hkbPoseMatchingGenerator", "startPlayingEventId"), ("hkbPoseMatchingGenerator", "startMatchingEventId"),
    ("hkbExpressionData", "assignmentEventIndex"),
}

VARIABLE_FIELDS = {("hkbStateMachine", "syncVariableIndex"), ("hkbExpressionData", "assignmentVariableIndex")}

NAMED = None

def is_named(cls):
    return any(n == "name" for n, _, _ in LAYOUTS.get(cls, (0, []))[1])

class Graph:
    def __init__(self, path):
        self.path = path
        self.pf = pf = Packfile.load(path)
        self.cls = dict(pf.objects)
        self.val = {o: pf.decode(o) for o in pf.objects}
        sd = pf.string_data()
        self.events = sd["events"] if sd else []
        self.variables = sd["variables"] if sd else []
        self.props = sd["properties"] if sd else []
        self.root = pf.root
        self.parents = defaultdict(list)
        for o in pf.objects:
            for slot, t in self.slots(o):
                self.parents[t].append((o, slot))

    def name(self, o):
        v = self.val.get(o, {})
        return v.get("name")

    def ev(self, i):
        if i is None or i < 0:
            return i
        return self.events[i] if i < len(self.events) else f"?event{i}"

    def var(self, i):
        if i is None or i < 0:
            return i
        return self.variables[i] if i < len(self.variables) else f"?var{i}"

    def prop(self, i):
        if i is None or i < 0:
            return i
        return self.props[i] if i < len(self.props) else f"?prop{i}"

    def desc(self, o):
        if o is None:
            return "null"
        c = self.cls[o]
        n = self.name(o)
        if c == "hkbStateMachineStateInfo":
            return f"{c}('{n}', id {self.val[o]['stateId']})"
        if n is not None:
            return f"{c}('{n}')"
        if c == "hkbExpressionCondition":
            return f"{c}('{self.val[o]['expression']}')"
        if c == "hkbStringEventPayload":
            return f"{c}('{self.val[o]['data']}')"
        if c in ("hkbBlenderGeneratorChild",):
            return f"{c}(-> {self.desc(self.val[o]['generator'])})"
        if c == "BSBoneSwitchGeneratorBoneData":
            return f"{c}(-> {self.desc(self.val[o]['pGenerator'])})"
        return f"{c}@{o:#x}"

    def elem_key(self, o):
        c = self.cls[o]
        if c == "hkbStateMachineStateInfo":
            return ("state", self.val[o]["stateId"])
        if is_named(c):
            return ("node", c, self.name(o))
        if c == "hkbBlenderGeneratorChild":
            g = self.val[o]["generator"]
            return ("bgc", self.elem_key(g) if g is not None else None)
        if c == "BSBoneSwitchGeneratorBoneData":
            g = self.val[o]["pGenerator"]
            return ("bsd", self.elem_key(g) if g is not None else None)
        return ("obj", c)

    def trans_key(self, t):
        return (self.ev(t["eventId"]), t["toStateId"], t["fromNestedStateId"], t["toNestedStateId"])

    def slots(self, o):

        out = []
        cls = self.cls[o]
        v = self.val[o]
        for name, t, off in LAYOUTS[cls][1]:
            self._slots(t, v[name], (name,), out)
        return out

    def _slots(self, t, val, path, out):
        if val is None:
            return
        if t == "ptr":
            out.append((path, int(val)))
            return
        if not isinstance(t, tuple):
            return
        if t[0] == "struct":
            for n, mt, mo in STRUCTS[t[1]][1]:
                self._slots(mt, val[n], path + (n,), out)
            return
        if t[0] != "arr":
            return
        et = t[1]
        if et == "ptr":
            seen = Counter()
            for k, e in enumerate(val):
                if e is None:
                    continue
                key = self.elem_key(int(e))
                seen[key] += 1
                out.append((path + (key, seen[key]), int(e)))
        elif isinstance(et, tuple) and et[0] == "struct":
            sname = et[1]
            seen = Counter()
            for k, e in enumerate(val):
                if sname == "hkbStateMachineTransitionInfo":
                    key = self.trans_key(e)
                elif sname in ("hkbEventProperty",):
                    key = (self.ev(e["id"]),)
                elif sname == "hkbClipTrigger":
                    key = (round(e["localTime"], 4), self.ev(e["event"]["id"]))
                elif sname == "hkRootLevelContainerNamedVariant":
                    key = (e["name"],)
                else:
                    key = (k,)
                seen[key] += 1
                for n, mt, mo in STRUCTS[sname][1]:
                    self._slots(mt, e[n], path + (key, seen[key], n), out)

    def sem(self, cls, name, t, val, struct_name=None):

        owner = struct_name or cls
        if val is None:
            return None
        if t == "ptr":
            return Ref(val)
        if isinstance(t, tuple):
            if t[0] == "struct":
                sname = t[1]
                out = OrderedDict()
                for n, mt, mo in STRUCTS[sname][1]:
                    out[n] = self.sem(cls, n, mt, val[n], sname)
                if sname == "hkbVariableBindingSetBinding":
                    idx = val["variableIndex"]
                    out["variableIndex"] = (self.prop(idx) if val["bindingType"] == 1 else self.var(idx))
                return out
            if t[0] == "arr":
                return [self.sem(cls, name, t[1], e, struct_name) for e in val]
            if t[0] == "enum":
                e = ENUMS[t[2]]
                names = e if isinstance(e, dict) else dict(enumerate(e))
                return names.get(val, val)
            if t[0] == "flags":
                return val
        if (owner, name) in EVENT_FIELDS:
            return self.ev(val)
        if (owner, name) in VARIABLE_FIELDS:
            return self.var(val)
        if isinstance(val, float):
            return round(val, 6)
        if isinstance(val, list):
            return [round(x, 6) for x in val]
        return val

    def semobj(self, o):
        cls = self.cls[o]
        return OrderedDict((n, self.sem(cls, n, t, self.val[o][n])) for n, t, off in LAYOUTS[cls][1])

def _shape(x):
    if isinstance(x, Ref) or x is None:
        return "REF"
    if isinstance(x, dict):
        return tuple((k, _shape(v)) for k, v in x.items())
    if isinstance(x, list):
        return tuple(_shape(v) for v in x)
    return x

def match_graphs(V, M, exclude=None):

    match, rev = {}, {}
    queue = []
    exclude = exclude or set()

    def pair(v, m):
        if v in match or m in rev:
            return
        if V.cls[v] != M.cls[m]:
            return
        if is_named(V.cls[v]) and V.name(v) != M.name(m):
            return
        if (V.cls[v], V.name(v)) in exclude and _shape(V.semobj(v)) != _shape(M.semobj(m)):
            return
        if V.cls[v] == "hkbStateMachineStateInfo" and (V.val[v]["stateId"] != M.val[m]["stateId"]):
            return
        match[v] = m
        rev[m] = v
        queue.append((v, m))

    def drain():
        while queue:
            v, m = queue.pop()
            ms = dict(M.slots(m))
            for slot, vt in V.slots(v):
                mt = ms.get(slot)
                if mt is not None:
                    pair(vt, mt)

    pair(V.root, M.root)
    drain()

    while True:
        before = len(match)
        vk = defaultdict(list)
        mk = defaultdict(list)
        for o, c in V.cls.items():
            if o not in match and is_named(c):
                vk[(c, V.name(o))].append(o)
        for o, c in M.cls.items():
            if o not in rev and is_named(c):
                mk[(c, M.name(o))].append(o)
        for k, vs in vk.items():
            if len(vs) == 1 and len(mk.get(k, ())) == 1:
                pair(vs[0], mk[k][0])

        drain()
        if len(match) == before:
            break
    return match, rev

def map_ref(x, match):
    return match.get(int(x), ("VANILLA-UNMATCHED", int(x))) if isinstance(x, Ref) else x

def cmp_values(V, M, match, rev, a, b, path, out, new_set):

    if isinstance(a, Ref) or isinstance(b, Ref):
        ta = match.get(int(a)) if isinstance(a, Ref) else None
        tb = int(b) if isinstance(b, Ref) else None
        if ta != tb or (a is None) != (b is None):
            out.append(dict(path=path, kind="pointer", old=V.desc(int(a)) if a is not None else "null",
                            new=(M.desc(tb) + (" [NEW]" if tb in new_set else " [vanilla]")) if tb is not None else "null",
                            new_ref=tb))
        return
    if isinstance(a, dict) and isinstance(b, dict):
        for k in a:
            cmp_values(V, M, match, rev, a[k], b.get(k), path + [k], out, new_set)
        return
    if isinstance(a, list) and isinstance(b, list):
        if a and isinstance(a[0], (Ref,)) or b and isinstance(b[0], Ref):

            import difflib
            am = [match.get(int(x), ("unmatched", int(x))) for x in a]
            bm = [int(x) for x in b]
            if am != bm:
                ops = []
                sm = difflib.SequenceMatcher(a=am, b=bm, autojunk=False)
                for tag, i1, i2, j1, j2 in sm.get_opcodes():
                    if tag == "equal":
                        continue
                    ops.append(dict(op=tag, old_index=[i1, i2], new_index=[j1, j2],
                                    old=[V.desc(int(x)) for x in a[i1:i2]],
                                    new=[M.desc(y) + (" [NEW]" if y in new_set else " [vanilla]") for y in bm[j1:j2]],
                                    new_refs=bm[j1:j2]))
                if all(o["op"] == "insert" for o in ops) and len(ops) == 1 and ops[0]["old_index"][0] == len(a):
                    kind = "array-append"
                elif all(o["op"] == "insert" for o in ops):
                    kind = "array-insert"
                elif all(o["op"] == "delete" for o in ops):
                    kind = "array-remove"
                elif all(o["op"] == "replace" and o["old_index"][1] - o["old_index"][0] == o["new_index"][1] - o["new_index"][0]
                         for o in ops):
                    kind = "array-element-replace"
                else:
                    kind = "array-mixed"
                out.append(dict(path=path, kind=kind, old_len=len(a), new_len=len(b), ops=ops))
            return
        if a and isinstance(a[0], dict) or b and isinstance(b[0], dict):
            res = diff_struct_array(V, M, match, a, b, path, new_set)
            if res:
                out.append(res)
            return

        ca = [canon(x, match) for x in a]
        cb = [canon(x, M_ident) for x in b]
        if ca != cb:
            import difflib
            sm = difflib.SequenceMatcher(a=ca, b=cb, autojunk=False)
            ops = []
            for tag, i1, i2, j1, j2 in sm.get_opcodes():
                if tag == "equal":
                    continue
                ops.append(dict(op=tag, old_index=[i1, i2], new_index=[j1, j2],
                                old=[readable(x, V, None) for x in a[i1:i2]],
                                new=[readable(x, M, new_set) for x in b[j1:j2]]))
            kind = "array"
            if len(ops) == 1 and ops[0]["op"] == "insert" and ops[0]["old_index"][0] == len(a):
                kind = "array-append"
            elif all(o["op"] == "insert" for o in ops):
                kind = "array-insert"
            elif all(o["op"] == "delete" for o in ops):
                kind = "array-remove"
            out.append(dict(path=path, kind=kind, old_len=len(a), new_len=len(b), ops=ops))
        return
    if a != b:
        out.append(dict(path=path, kind="value", old=a, new=b))

def struct_key(e):

    if "toStateId" in e:
        return ("transition", e["eventId"], e["toStateId"], e["fromNestedStateId"], e["toNestedStateId"])
    if "memberPath" in e:
        return ("binding", e["memberPath"])
    if "expression" in e:
        return ("expression", e["expression"])
    if "localTime" in e and "event" in e:
        return ("trigger", e["event"]["id"], e["localTime"], e["relativeToEndOfClip"])
    if set(e) == {"id", "payload"}:
        return ("event", e["id"])
    return None

def diff_struct_array(V, M, match, a, b, path, new_set):
    ka = [struct_key(x) for x in a]
    kb = [struct_key(x) for x in b]
    if None in ka or None in kb:
        ca = [canon(x, match) for x in a]
        cb = [canon(x, M_ident) for x in b]
        if ca == cb:
            return None
        return dict(path=path, kind="array", old_len=len(a), new_len=len(b),
                    old=[readable(x, V, None) for x in a], new=[readable(x, M, new_set) for x in b])
    def occ(keys):
        seen = Counter()
        out = []
        for k in keys:
            seen[k] += 1
            out.append((k, seen[k]))
        return out
    oa, ob = occ(ka), occ(kb)
    ia = {k: i for i, k in enumerate(oa)}
    ib = {k: i for i, k in enumerate(ob)}
    removed = [dict(index=ia[k], element=readable(a[ia[k]], V, None)) for k in oa if k not in ib]
    added = [dict(index=ib[k], element=readable(b[ib[k]], M, new_set)) for k in ob if k not in ia]
    changed = []
    for k in oa:
        if k in ib:
            sub = []
            cmp_values(V, M, match, None, a[ia[k]], b[ib[k]], [], sub, new_set)
            if sub:
                changed.append(dict(old_index=ia[k], new_index=ib[k], key=[str(x) for x in k[0]], edits=sub))
    kept_a = [k for k in oa if k in ib]
    kept_b = [k for k in ob if k in ia]
    if not removed and not added and not changed and kept_a == kept_b:
        return None
    if removed and not added and not changed:
        kind = "array-remove"
    elif added and not removed and not changed and all(x["index"] >= len(kept_b) for x in added) and kept_a == kept_b:
        kind = "array-append"
    elif added and not removed and not changed:
        kind = "array-insert"
    elif changed and not added and not removed:
        kind = "element-edit"
    else:
        kind = "array-mixed"
    return dict(path=path, kind=kind, old_len=len(a), new_len=len(b), removed=removed, added=added,
                changed=changed, reordered=kept_a != kept_b)

class _Ident(dict):
    def get(self, k, d=None):
        return k

M_ident = _Ident()

def canon(x, match):
    if isinstance(x, Ref):
        return ("ref", match.get(int(x), ("unmatched", int(x))))
    if isinstance(x, dict):
        return tuple((k, canon(v, match)) for k, v in x.items())
    if isinstance(x, list):
        return tuple(canon(v, match) for v in x)
    return x

def readable(x, G, new_set):
    if isinstance(x, Ref):
        return G.desc(int(x)) + ((" [NEW]" if int(x) in new_set else "") if new_set is not None else "")
    if isinstance(x, dict):
        return {k: readable(v, G, new_set) for k, v in x.items()}
    if isinstance(x, list):
        return [readable(v, G, new_set) for v in x]
    return x

def diff_files(vpath, mpath, exclude=None):
    V, M = Graph(vpath), Graph(mpath)
    match, rev = match_graphs(V, M, exclude)
    new = [o for o in M.cls if o not in rev]
    new_set = set(new)
    dropped = [o for o in V.cls if o not in match]
    report = OrderedDict()
    report["vanilla"] = vpath
    report["modified"] = mpath
    report["objects"] = dict(vanilla=len(V.cls), modified=len(M.cls), matched=len(match), new=len(new),
                             dropped=len(dropped))
    report["new_by_class"] = dict(Counter(M.cls[o] for o in new).most_common())
    report["dropped"] = [V.desc(o) for o in dropped]

    def table_diff(a, b):
        return dict(prefix_preserved=b[:len(a)] == a, added=b[len(a):] if b[:len(a)] == a else None,
                    removed=[x for x in a if x not in b])
    report["events"] = table_diff(V.events, M.events)
    report["variables"] = table_diff(V.variables, M.variables)
    report["character_properties"] = table_diff(V.props, M.props)

    changed = []
    skip = {"hkbBehaviorGraphStringData", "hkbBehaviorGraphData", "hkbVariableValueSet", "hkbCharacterStringData",
            "hkbCharacterData"}
    for v, m in match.items():
        if V.cls[v] in skip:
            continue
        out = []
        sa, sb = V.semobj(v), M.semobj(m)
        for k in sa:
            cmp_values(V, M, match, rev, sa[k], sb[k], [k], out, new_set)
        if out:
            changed.append(OrderedDict(vanilla=f"{v:#x}", modified=f"{m:#x}", object=V.desc(v),
                                       anchor=anchor(V, v), edits=out))
    report["changed"] = changed

    roots = []
    for o in new:
        for owner, slot in M.parents.get(o, []):
            if owner in rev:
                roots.append(dict(new=M.desc(o), ref=f"{o:#x}", from_object=V.desc(rev[owner]),
                                  slot=list(map(str, slot))))
    report["new_roots"] = roots

    ext = []
    for o in new:
        for slot, t in M.slots(o):
            if t in rev:
                ext.append(dict(new=M.desc(o), slot=list(map(str, slot)), vanilla=V.desc(rev[t])))
    report["new_to_vanilla_refs"] = ext
    return V, M, match, rev, new, report

def anchor(G, o):

    chain = []
    cur = o
    seen = set()
    while cur is not None and cur not in seen:
        seen.add(cur)
        ps = G.parents.get(cur, [])
        if not ps:
            break
        owner, slot = ps[0]
        c = G.cls[owner]
        if c == "hkbStateMachineStateInfo":
            chain.append(f"state '{G.name(owner)}' (id {G.val[owner]['stateId']})")
        elif is_named(c):
            chain.append(f"{c} '{G.name(owner)}'")
        cur = owner
        if len(chain) >= 3:
            break
    return dict(object=G.desc(o), refcount=len(G.parents.get(o, [])), owners=chain)

def main(argv):
    vpath, mpath = argv[1], argv[2]
    V, M, match, rev, new, rep = diff_files(vpath, mpath)
    js = None
    if "--json" in argv:
        js = argv[argv.index("--json") + 1]
        with open(js, "w", encoding="utf-8") as fh:
            json.dump(rep, fh, indent=1, default=str)
    o = rep["objects"]
    print(f"{mpath}: matched {o['matched']}/{o['vanilla']} vanilla, new {o['new']}, dropped {o['dropped']}, "
          f"changed {len(rep['changed'])}")
    print("  new by class:", rep["new_by_class"])
    print("  dropped:", rep["dropped"][:20])
    for k in ("events", "variables", "character_properties"):
        print(f"  {k}: +{len(rep[k]['added'] or [])} prefix={rep[k]['prefix_preserved']} removed={rep[k]['removed']}")
    for c in rep["changed"]:
        print("  CHANGED", c["object"], "<-", c["anchor"]["owners"])
        for e in c["edits"]:
            print("     ", json.dumps(e, default=str)[:400])

if __name__ == "__main__":
    main(sys.argv)
