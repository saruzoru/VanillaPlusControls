# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Saruzoru

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, sys.argv[1])
import make_graft as mg
import vpc_jump_lean as v

BUSY = ("(IsAttacking||IsBlocking||IsBashing||IsEquipping||IsUnequipping||IsCastingDual||IsCastingRight||IsCastingLeft)")
START = [f"fJumpUpperBodyBlend = 1.00*{BUSY}"]
BLEND = f"fJumpUpperBodyBlend = fJumpUpperBodyBlend + 10*fVPC_TimeDeltaSmooth*((1.00*{BUSY}) - fJumpUpperBodyBlend)"
TWIST = ["fJumpTwist = 55*fJumpUpperBodyBlend*(iRightHandType == 7)",
         "fVPC_JumpTwistHead = 45*fJumpUpperBodyBlend*(iRightHandType == 7)", BLEND]
SPEED = v.SPEED_ZERO

LEAN = ["fVPC_SpeedInterpX = fVPC_SpeedX", "fVPC_SpeedInterpY = fVPC_SpeedY",
        "fVPC_LeanX = 0.7*fVPC_LeanX", "fVPC_LeanY = 0.7*fVPC_LeanY", "fVPC_Turn = 0.7*fVPC_Turn"]
STATES = ((1, "Takeoff", "JumpStanding_MG"), (2, "Fall", "ModifierGenerator00"), (3, "Land", "JumpLand_MG"),
          (4, "TakeoffDir", "JumpFastDirectional_MG"), (5, "FallDir", "ModifierGenerator04"), (6, "LandDir", "ModifierGenerator03"))

def layer(R, gens, first_person):
    e_land_end = v.effect("VPC_JumpLandEndBlend", v.CONTINUE, v.EV_PROCESS_ALL, bindings=v.binding_set(("duration", "BlendJump")))
    e_default_v = v.effect("VPC_JumpDefaultBlend", v.BLEND, v.EV_DEFAULT, bindings=v.binding_set(("duration", "blendDefault")))
    e_start = v.effect("VPC_JumpStartBlend", v.BLEND, v.EV_PROCESS_ALL, bindings=v.binding_set(("duration", "blendDefault")))
    e_fall = v.effect("VPC_JumpFallBlend", v.CONTINUE, v.EV_PROCESS_ALL, 0.5)
    e_land = v.effect("VPC_JumpLandBlend", v.CONTINUE, v.EV_PROCESS_ALL, 0.1)
    c_not_rolling = v.condition("!bIsRolling")
    c_fall = v.condition("!bInJumpState && !bIsRolling")
    nf, t = v.DISABLE_CONDITION, v.transition

    def ways(end=0, start=False, fall=(2, 5), land=True):
        out = [t("JumpLandEnd", 0, e_land_end, None, end, nf)]
        if start:
            out += [t("JumpStandingStart", 1, e_start, None, 0, nf), t("JumpDirectionalStart", 4, e_start, None, 0, nf)]
        out += [t(ev, to, e_fall, None, 0, nf) for ev, to in (("JumpFall", 2), ("JumpFallDirectional", 5)) if to in fall]
        if land:
            out += [t("JumpLand", 3, e_land, None, 0, nf), t("JumpLandDirectional", 6, e_land, None, 0, nf)]
        return v.transitions(*out)

    up = None if first_person else v.events("JumpUp")
    states = [
        v.state("VPC_Ground", 0, R, trans=v.transitions(
            t("JumpLandEnd", 0, e_land_end, c_not_rolling),
            t("JumpStandingStart", 1, e_start, c_not_rolling, 1),
            t("JumpDirectionalStart", 4, e_start, c_not_rolling, 1),
            t("JumpFall", 2, e_fall, c_fall),
            t("JumpFallDirectional", 5, e_fall, c_fall))),
        v.state("VPC_Takeoff", 1, gens[1], enter=up, trans=ways(1)),
        v.state("VPC_Fall", 2, gens[2], trans=ways(1, True, (5,))),
        v.state("VPC_Land", 3, gens[3], enter=v.events("JumpDown"), trans=ways(0, True, land=False)),
        v.state("VPC_TakeoffDir", 4, gens[4], enter=up, trans=ways(1)),
        v.state("VPC_FallDir", 5, gens[5], trans=ways(1, True, (2,))),

        v.state("VPC_LandDir", 6, gens[6], enter=v.events("JumpLandEnd", "JumpDown"), trans=ways(0, True, land=False)),
    ]
    return v.state_machine(v.NAME_JUMP_LAYER, states, v.transitions(
        t("SwimStart", 0, e_default_v, None, 5, v.LOCAL_WILDCARD | v.DISABLE_CONDITION)))

def plain_3p(R):
    keep = v._jump_3p(R)
    x_twist = v.expressions("VPC_JumpTwistExpr", TWIST + LEAN)
    t_body = v.twist("VPC_JumpTwistBody", (4, 4), (0.0, 0.0, -1.0, 0.0), v.MODEL, v.binding_set(("twistAngle", "fJumpTwist")))
    t_head = v.twist("VPC_JumpTwistHead", (36, 36), (0.0, 0.0, 1.0, 0.0), v.LOCAL, v.binding_set(("twistAngle", "fVPC_JumpTwistHead")))
    once = v.node("BSModifyOnceModifier", userData=v.UD_ONCE, name="VPC_JumpStartOnce", enable=True,
                  pOnActivateModifier=v.expressions("VPC_JumpStartExpr", START), pOnDeactivateModifier=None)
    l_air = v.modifier_list("VPC_JumpTwistList", [x_twist, t_body, t_head, v.expressions("VPC_JumpSpeedZero", SPEED)])
    l_start = v.modifier_list("VPC_JumpStartList", [once, l_air])
    l_land = v.modifier_list("VPC_JumpLandTwistList", [x_twist, t_body, t_head])
    b_upper = v.binding_set(("blendParameter", "fJumpUpperBodyBlend"))
    w_up, w_low = v.bone_weights(v.MASK_UP_3P), v.bone_weights(v.MASK_LOW_3P)
    c_nr, c_ar = v.blend_child(R, 0.01), v.blend_child(R, 1.0, bone_weights=w_up)
    gens = {}
    for k, label, vanilla in STATES:
        J = v.Anchor("hkbModifierGenerator", vanilla)
        n = v.blender(f"VPC_Jump{label}Free", [c_nr, v.blend_child(J, 1.0)])
        a = v.blender(f"VPC_Jump{label}Busy", [c_ar, v.blend_child(J, 1.0, bone_weights=w_low)])
        u = v.blender(f"VPC_Jump{label}Upper", [v.blend_child(n, 0.0), v.blend_child(a, 1.0)], flags=17, bindings=b_upper)
        gens[k] = v.modifier_generator(f"VPC_Jump{label}", l_start if k in (1, 4) else l_land if k in (3, 6) else l_air, u)
    keep["layer"] = layer(R, gens, False)
    return keep

def plain_1p(R):
    keep = v._jump_1p(R)
    x_blend = v.expressions("VPC_JumpTwistExpr", [BLEND] + LEAN)
    l_air = v.modifier_list("VPC_JumpTwistList", [x_blend, v.expressions("VPC_JumpSpeedZero", SPEED)])
    once = v.node("BSModifyOnceModifier", userData=v.UD_ONCE, name="VPC_JumpStartOnce", enable=True,
                  pOnActivateModifier=v.expressions("VPC_JumpStartExpr", START), pOnDeactivateModifier=None)
    l_start = v.modifier_list("VPC_JumpStartList", [once, l_air])
    b_upper = v.binding_set(("blendParameter", "fJumpUpperBodyBlend"))
    w_p, w_q = v.bone_weights(v.MASK_P_1P), v.bone_weights(v.MASK_Q_1P)
    c_nr, c_r = v.blend_child(R, 0.01, 0.0), v.blend_child(R, 1.0, 0.0, w_p)
    gens = {}
    for k, label, vanilla in STATES:
        J = v.Anchor("hkbModifierGenerator", vanilla)
        n = v.blender(f"VPC_Jump{label}Free", [c_nr, v.blend_child(J, 1.0)])
        a = v.blender(f"VPC_Jump{label}Mix", [c_r, v.blend_child(J, 1.0, 1.0, w_q)])
        u = v.blender(f"VPC_Jump{label}Upper", [v.blend_child(n, 0.0), v.blend_child(a, 1.0)], flags=17, bindings=b_upper)
        gens[k] = v.modifier_generator(f"VPC_Jump{label}", l_start if k in (1, 4) else x_blend if k in (3, 6) else l_air, u)
    keep["layer"] = layer(R, gens, True)
    return keep

def main():
    van, old, out = Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4])
    mg.vjl.jump_layer = lambda fp: (plain_1p if fp else plain_3p)(v.Anchor("hkbStateMachine", "RootBehaviorGraph"))
    w = mg.Writer()
    w.raw(b"VPCG")
    w.u32(1)
    w.u32(2)
    for fp, view in ((False, ""), (True, "_1stperson/")):
        key = rf"meshes\actors\character\{view}behaviors\0_master.hkx".replace("/", "\\")
        fb = mg.FileBuilder(key, van / f"actors/character/{view}behaviors/0_master.hkx",
                            old / f"actors/character/{view}Behaviors/0_Master.hkx", match=False)
        f = mg.own_jump_feature(fb, fp)
        fb.features.append(f)
        mg.write_file(w, fb)
        print(key, len(f.objects), "objects", len(f.ops), "edits", "| variables:", ", ".join(f.variables))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(bytes(w.b))
    print(out.name, len(w.b), "bytes")

main()
