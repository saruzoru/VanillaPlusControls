# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Saruzoru

from hkxpack import LAYOUTS, STRUCTS

CONTINUE_IF_CYCLIC_BLEND_IF_ACYCLIC, CONTINUE, RESET, BLEND = 0, 1, 2, 3
EV_DEFAULT, EV_PROCESS_ALL = 0, 1
LINEAR = 0
MODEL, LOCAL = 0, 1
BINDING_VARIABLE = 0

DISABLE_CONDITION, ALLOW_SELF, LOCAL_WILDCARD = 256, 512, 2048

UD_SM, UD_MODGEN, UD_LIST, UD_EXPR, UD_ISACTIVE, UD_ONCE, UD_TWIST, UD_BLEND, UD_EFFECT = 0, 1, 1, 2, 2, 3, 1, 0, 0

_F1, _F7 = 0x3F800000, 0x40E00000
VARIABLES = {
    "bIsLanding": (0, 0, 0, 0), "fJumpUpperBodyBlend": (4, 0, 0, 0), "fJumpTwist": (4, 0, 0, 0),
    "fVPC_JumpTwistStart": (4, 0, 0, 0), "fVPC_JumpTwistHead": (4, 0, 0, 0),

    "bIsRolling": (0, 0, 0, 0), "bUse360Combat": (0, 0, 0, 0),

    "fVPC_TimeDeltaSmooth": (4, 0, 0, 0), "fVPC_Moving": (4, 0, 0, 0),
    "fVPC_SpeedX": (4, 0, 0, 0), "fVPC_SpeedY": (4, 0, 0, 0),
    "fVPC_SpeedInterpX": (4, 0, 0, 0), "fVPC_SpeedInterpY": (4, 0, 0, 0),
    "fVPC_LeanTargetX": (4, 0, 0, 0), "fVPC_LeanTargetY": (4, 0, 0, 0),
    "fVPC_LeanX": (4, 0, 0, 0), "fVPC_LeanY": (4, 0, 0, 0),
    "bVPC_Move360": (0, 0, 0, 0),
    "fVPC_TurnTarget": (4, 0, 0, 0), "fVPC_Turn": (4, 0, 0, 0), "fVPC_Use360": (4, 0, 0, 0),

    "fLeanMult_ThirdPerson": (4, 0, 0, _F1), "fLeanMult_FirstPerson": (4, 0, 0, _F1),
    "fVPC_MaxLeanAngle": (4, 0, 0, _F7), "bVPC_HeadCounterLean": (0, 0, 0, 1),
    "fVPC_LeanSide": (4, 0, 0, 0), "fVPC_LeanForward": (4, 0, 0, 0), "fVPC_LeanScale": (4, 0, 0, 0),

    "fRandomNoiseMult": (4, 0, 0, _F1), "fVPC_NoiseTime": (4, 0, 0, 0),
    "fVPC_NoiseX": (4, 0, 0, 0), "fVPC_NoiseY": (4, 0, 0, 0),
}

NAME_JUMP_LAYER = "VPC_JumpLayer"
NAME_LEAN_LIST = "VPC_LeanList"
NAME_LEAN_EXPR = "VPC_LeanExpr"
NAME_JUMP_TIMING = "VPC_JumpTiming"

class Anchor:

    def __init__(self, cls, name, derefs=()):
        self.key = ("node", cls, name, tuple(derefs))

class Node:

    def __init__(self, cls, values):
        self.cls = cls
        self.values = values

def _default(t):
    if t in ("ptr", "str"):
        return None
    if isinstance(t, str):
        return 0.0 if t == "f32" else ([0.0] * 4 if t in ("vec4", "quat") else 0)
    if t[0] in ("enum", "flags"):
        return 0
    if t[0] == "arr":
        return []
    return {n: _default(mt) for n, mt, _ in STRUCTS[t[1]][1]}

def node(cls, **kw):
    members = LAYOUTS[cls][1]
    names = {n for n, _, _ in members}
    unknown = set(kw) - names
    if unknown:
        raise KeyError(f"{cls}: no member {unknown}")
    return Node(cls, {n: (kw[n] if n in kw else _default(t)) for n, t, _ in members})

def binding_set(*bindings, enable_index=-1):

    return node("hkbVariableBindingSet", bindings=[
        dict(memberPath=path, variableIndex=var, bitIndex=-1, bindingType=BINDING_VARIABLE) for path, var in bindings],
        indexOfBindingToEnable=enable_index)

def effect(name, self_mode, event_mode, duration=0.0, bindings=None):
    return node("hkbBlendingTransitionEffect", variableBindingSet=bindings, userData=UD_EFFECT, name=name,
                selfTransitionMode=self_mode, eventMode=event_mode, duration=duration,
                toGeneratorStartTimeFraction=0.0, flags=0, endMode=0, blendCurve=0)

def condition(text):
    return node("hkbExpressionCondition", expression=text)

def interval():
    return dict(enterEventId=-1, exitEventId=-1, enterTime=0.0, exitTime=0.0)

def transition(event, to, eff, cond=None, priority=0, flags=0):
    return dict(triggerInterval=interval(), initiateInterval=interval(), transition=eff, condition=cond,
                eventId=event, toStateId=to, fromNestedStateId=0, toNestedStateId=0, priority=priority, flags=flags)

def transitions(*items):
    return node("hkbStateMachineTransitionInfoArray", transitions=list(items))

def events(*names):
    return node("hkbStateMachineEventPropertyArray", events=[dict(id=n, payload=None) for n in names])

def state(name, state_id, gen, enter=None, trans=None):
    return node("hkbStateMachineStateInfo", variableBindingSet=None, listeners=[], enterNotifyEvents=enter,
                exitNotifyEvents=None, transitions=trans, generator=gen, name=name, stateId=state_id,
                probability=1.0, enable=True)

def state_machine(name, states, wildcards):
    return node("hkbStateMachine", userData=UD_SM, name=name,
                eventToSendWhenStateOrTransitionChanges=dict(id=-1, payload=None), startStateChooser=None,
                startStateId=0, returnToPreviousStateEventId=-1, randomTransitionEventId=-1,
                transitionToNextHigherStateEventId=-1, transitionToNextLowerStateEventId=-1, syncVariableIndex=-1,
                wrapAroundStateId=False, maxSimultaneousTransitions=32, startStateMode=0, selfTransitionMode=0,
                states=states, wildcardTransitions=wildcards)

def blend_child(gen, weight, wfm=1.0, bone_weights=None):
    return node("hkbBlenderGeneratorChild", variableBindingSet=None, generator=gen, boneWeights=bone_weights,
                weight=weight, worldFromModelWeight=wfm)

def blender(name, children, flags=0, bindings=None):
    return node("hkbBlenderGenerator", variableBindingSet=bindings, userData=UD_BLEND, name=name,
                referencePoseWeightThreshold=0.0, blendParameter=1.0, minCyclicBlendParameter=0.0,
                maxCyclicBlendParameter=1.0, indexOfSyncMasterChild=-1, flags=flags, subtractLastChild=False,
                children=children)

def bone_weights(values):
    return node("hkbBoneWeightArray", variableBindingSet=None, boneWeights=list(values))

def modifier_generator(name, modifier, gen):
    return node("hkbModifierGenerator", userData=UD_MODGEN, name=name, modifier=modifier, generator=gen)

def modifier_list(name, modifiers):
    return node("hkbModifierList", userData=UD_LIST, name=name, enable=True, modifiers=modifiers)

def expressions(name, lines):
    data = node("hkbExpressionDataArray", expressionsData=[
        dict(expression=text, assignmentVariableIndex=-1, assignmentEventIndex=-1, eventMode=0) for text in lines])
    return node("hkbEvaluateExpressionModifier", userData=UD_EXPR, name=name, enable=True, expressions=data)

def twist(name, bones, axis, coords, bindings):
    return node("hkbTwistModifier", variableBindingSet=bindings, userData=UD_TWIST, name=name, enable=True,
                axisOfRotation=list(axis), twistAngle=0.0, startBoneIndex=bones[0], endBoneIndex=bones[1],
                setAngleMethod=LINEAR, rotationAxisCoordinates=coords, isAdditive=True)

def mask(n, groups, default=0.0):

    w = [default] * n
    for value, bones in groups.items():
        for b in bones:
            for i in (range(b[0], b[1] + 1) if isinstance(b, tuple) else [b]):
                w[i] = value
    return w

BUSY_BOW = ("IsAttacking||(IsAttackReady*(1 - (iRightHandType == 7)))||IsEquipping||IsUnequipping||IsCastingDual||"
            "IsCastingRight||IsCastingLeft")
NOT_BUSY = "!IsAttacking && !IsAttackReady && !IsEquipping &&!IsUnequipping && !IsCastingDual && !IsCastingRight && !IsCastingLeft"
NOT_BUSY_1P = "(!IsAttacking && !IsAttackReady && !IsEquipping && !IsUnequipping && !IsCastingDual && !IsCastingRight && !IsCastingLeft)"
BUSY_1P = "(IsAttacking||IsAttackReady||IsEquipping||IsUnequipping||IsCastingDual||IsCastingRight||IsCastingLeft)"
NEVER = "!IsAttacking && IsAttacking"

_MOVE_ANGLE = ("fVPC_Moving*(360*Direction - 360*(Direction > 0.5))*(-Direction > -0.26) + "
               "fVPC_Moving*(360*Direction - 360*(Direction > 0.5))*(Direction > 0.74)")

JUMP_START = [
    f"fVPC_JumpTwistStart = {_MOVE_ANGLE}",
    f"fJumpUpperBodyBlend = 1.00*({BUSY_BOW})",
]
JUMP_TWIST = [
    f"fVPC_JumpTwistStart = fVPC_JumpTwistStart + 4*fVPC_TimeDeltaSmooth*(({_MOVE_ANGLE}) - fVPC_JumpTwistStart)",
    "fJumpTwist = fVPC_JumpTwistStart*(1 - fJumpUpperBodyBlend) + 55*fJumpUpperBodyBlend*(iRightHandType == 7)",
    "fVPC_JumpTwistHead = 45*fJumpUpperBodyBlend*(iRightHandType == 7)",
    f"fJumpUpperBodyBlend = fJumpUpperBodyBlend + 10*fVPC_TimeDeltaSmooth*((1.00*({BUSY_BOW})) - fJumpUpperBodyBlend)",
]
SPEED_ZERO = ["Speed = 0"]

def _lean_lines(first_person):
    lm = "fLeanMult_FirstPerson" if first_person else "fLeanMult_ThirdPerson"
    gain, base = ("0.000075", "50") if first_person else ("0.0005", "200")
    lines = ["fVPC_TimeDeltaSmooth = fVPC_TimeDeltaSmooth + 0.033333*(TimeDelta - fVPC_TimeDeltaSmooth)",
             "fVPC_SpeedX = Speed*sind(360*Direction)",
             "fVPC_SpeedY = Speed*cosd(360*Direction)",
             "fVPC_SpeedInterpX = fVPC_SpeedInterpX + (10*fVPC_TimeDeltaSmooth*(fVPC_SpeedX - fVPC_SpeedInterpX))",
             "fVPC_SpeedInterpY = fVPC_SpeedInterpY + (10*fVPC_TimeDeltaSmooth*(fVPC_SpeedY - fVPC_SpeedInterpY))"]
    for ax in "XY":
        lines.append(f"fVPC_LeanTarget{ax} = clamp({lm}*{gain}*(!bIsRolling)*(0.002*pow(Speed,2) + {base})*"
                     f"clamp(fVPC_Speed{ax} - fVPC_SpeedInterp{ax}, -120, 120), -30*{lm}, 30*{lm})")
    for ax in "XY":
        lines.append(f"fVPC_Lean{ax} = fVPC_Lean{ax} + (4*fVPC_TimeDeltaSmooth*clamp(-0.0086*Speed + 4, 1, 4)*"
                     f"(fVPC_LeanTarget{ax} - fVPC_Lean{ax}))")
    side = ("clamp(clamp(-20*pow(Direction - 0.5, 2) + 1.3, 0, 1) - clamp(20*pow(Direction - 0.5, 2) - 0.3, 0, 1)")
    if first_person:
        lines.append(f"fVPC_TurnTarget = clamp({lm}*0.00015*(0.5*Speed + 0.00125*pow(Speed,2))*TurnDelta*{side} - "
                     f"(10.0*bIsRolling), -1, 1), -30*{lm}, 30*{lm})")
    else:
        lines.append(f"fVPC_TurnTarget = clamp({lm}*0.0005*(!bIsRiding)*(0.5*Speed + 0.00125*pow(Speed,2))*TurnDelta*"
                     f"{side} - (10.0*fVPC_Use360) - (10.0*bVPC_Move360) - (10.0*bIsRolling), -1, 1), "
                     f"-30*{lm}, 30*{lm})")
    lines.append("fVPC_Turn = fVPC_Turn + (4*fVPC_TimeDeltaSmooth*(fVPC_TurnTarget - fVPC_Turn))")
    if first_person:
        lines += ["fVPC_NoiseTime = fVPC_NoiseTime + (3.14*TimeDelta) - 31.4*(fVPC_NoiseTime >= 31.4)",
                  "fVPC_NoiseX = 0.25*fRandomNoiseMult*sin(1*fVPC_NoiseTime)*sin(1*pow(fVPC_NoiseTime, 0.66))",
                  "fVPC_NoiseY = 0.25*fRandomNoiseMult*sin(1*fVPC_NoiseTime)*sin(1*pow(fVPC_NoiseTime, 0.72))"]
    lines.append("fVPC_Moving = fVPC_Moving + 5*fVPC_TimeDeltaSmooth*(1.00*(Speed > 10) - fVPC_Moving)")
    if not first_person:
        lines += ["fVPC_Use360 = fVPC_Use360 + 10*fVPC_TimeDeltaSmooth*clamp(1.00*bUse360Combat - fVPC_Use360, -0.5, 0.5)",
                  "fVPC_LeanSide = fVPC_LeanX + fVPC_Turn",
                  "fVPC_LeanForward = fVPC_LeanY",
                  "fVPC_LeanScale = fVPC_MaxLeanAngle / max(0.0001, max(fVPC_MaxLeanAngle, "
                  "sqrt(pow(fVPC_LeanSide,2) + pow(fVPC_LeanForward,2))))",
                  "fVPC_LeanSide = fVPC_LeanSide * fVPC_LeanScale",
                  "fVPC_LeanForward = fVPC_LeanForward * fVPC_LeanScale"]
    return lines

MASK_UP_3P = mask(99, {1.0: [1, 2, 3, (24, 32), (37, 49), (52, 60), 62, 63, (67, 96)]})
MASK_LOW_3P = [1.0 - w for w in MASK_UP_3P[:97]]
MASK_P_1P = mask(99, {1.0: [(0, 4), (27, 32), 38, 39, (42, 45), 47, 48, (52, 59), (67, 96)],
                      0.75: [(5, 26), (33, 37), 40, 41, 46, (49, 51), (60, 66)], 0.5: [97], 0.0: [98]})
MASK_Q_1P = [1.0 - w for w in MASK_P_1P]

def jump_layer(first_person):

    R = Anchor("hkbStateMachine", "RootBehaviorGraph")
    return _jump_1p(R) if first_person else _jump_3p(R)

def _jump_3p(R):
    J = {1: Anchor("hkbModifierGenerator", "JumpStanding_MG"), 2: Anchor("hkbModifierGenerator", "ModifierGenerator00"),
         3: Anchor("hkbModifierGenerator", "JumpLand_MG")}
    b_default = binding_set(("duration", "blendDefault"))
    e_land_end = effect("VPC_JumpLandEndBlend", CONTINUE, EV_PROCESS_ALL, bindings=binding_set(("duration", "BlendJump")))
    e_default_v = effect("VPC_JumpDefaultBlend", BLEND, EV_DEFAULT, bindings=b_default)
    e_default_p = effect("VPC_JumpStartBlend", BLEND, EV_PROCESS_ALL, bindings=b_default)
    e_reset_v = effect("VPC_JumpResetBlend", RESET, EV_DEFAULT, bindings=binding_set(("duration", "blendDefault")))
    e_fall = effect("VPC_JumpFallBlend", CONTINUE, EV_PROCESS_ALL, 0.5)
    e_land = effect("VPC_JumpLandBlend", CONTINUE, EV_PROCESS_ALL, 0.1)
    e_landdir = effect("VPC_JumpLandDirBlend", CONTINUE, EV_PROCESS_ALL, 0.1)
    c_not_rolling = condition("!bIsRolling")
    c_fall = condition("!bInJumpState && !bIsRolling")
    c_never = condition(NEVER)
    c_not_busy = condition(NOT_BUSY)

    x_twist = expressions("VPC_JumpTwistExpr", JUMP_TWIST)
    t_body = twist("VPC_JumpTwistBody", (4, 4), (0.0, 0.0, -1.0, 0.0), MODEL, binding_set(("twistAngle", "fJumpTwist")))
    t_head = twist("VPC_JumpTwistHead", (36, 36), (0.0, 0.0, 1.0, 0.0), LOCAL,
                   binding_set(("twistAngle", "fVPC_JumpTwistHead")))
    x_speed = expressions("VPC_JumpSpeedZero", SPEED_ZERO)
    once = node("BSModifyOnceModifier", userData=UD_ONCE, name="VPC_JumpStartOnce", enable=True,
                pOnActivateModifier=expressions("VPC_JumpStartExpr", JUMP_START), pOnDeactivateModifier=None)
    l_twist = modifier_list("VPC_JumpTwistList", [x_twist, t_body, t_head, x_speed])
    mods = {1: modifier_list("VPC_JumpStartList", [once, l_twist]), 2: l_twist,
            3: modifier_list("VPC_JumpLandTwistList", [x_twist, t_body, t_head])}

    b_upper = binding_set(("blendParameter", "fJumpUpperBodyBlend"))
    w_up, w_low = bone_weights(MASK_UP_3P), bone_weights(MASK_LOW_3P)
    c_nr = blend_child(R, 0.01)
    c_ar = blend_child(R, 1.0, bone_weights=w_up)
    gens = {}
    for k, label in ((1, "Start"), (2, "Fall"), (3, "Land")):
        n = blender(f"VPC_Jump{label}Free", [c_nr, blend_child(J[k], 1.0)])
        a = blender(f"VPC_Jump{label}Busy", [c_ar, blend_child(J[k], 1.0, bone_weights=w_low)])
        u = blender(f"VPC_Jump{label}Upper", [blend_child(n, 0.0), blend_child(a, 1.0)], flags=17, bindings=b_upper)
        gens[k] = modifier_generator(f"VPC_Jump{label}", mods[k], u)

    nf = DISABLE_CONDITION
    s0 = state("VPC_Ground", 0, R, trans=transitions(
        transition("JumpLandEnd", 0, e_land_end, c_not_rolling),
        transition("JumpStandingStart", 1, e_default_p, c_not_rolling, 1),
        transition("JumpDirectionalStart", 1, e_default_p, c_not_rolling, 1),
        transition("JumpFall", 2, e_fall, c_fall),
        transition("JumpFallDirectional", 2, e_fall, c_fall)))
    s1 = state("VPC_Takeoff", 1, gens[1], enter=events("JumpUp"), trans=transitions(
        transition("JumpLandEnd", 0, e_land_end, None, 1, nf),
        transition("JumpFall", 2, e_fall, None, 0, nf),
        transition("JumpFallDirectional", 2, e_fall, None, 0, nf),
        transition("JumpLand", 3, e_land, None, 0, nf),
        transition("JumpLandDirectional", 3, e_land, None, 0, nf)))
    s2 = state("VPC_Fall", 2, gens[2], trans=transitions(
        transition("JumpLandEnd", 0, e_land_end, None, 1, nf),
        transition("JumpStandingStart", 2, e_default_p, None, 0, nf),
        transition("JumpDirectionalStart", 2, e_default_p, None, 0, nf),
        transition("JumpLand", 3, e_land, None, 0, nf),
        transition("JumpLandDirectional", 3, e_land, None, 0, nf)))
    s3 = state("VPC_Land", 3, gens[3], enter=events("JumpDown"), trans=transitions(
        transition("JumpLandEnd", 0, e_land_end, None, 0, nf),
        transition("JumpStandingStart", 1, e_default_p, None, 0, nf),
        transition("JumpDirectionalStart", 1, e_default_p, None, 0, nf),
        transition("JumpFall", 2, e_fall, None, 0, nf),
        transition("JumpFallDirectional", 2, e_fall, None, 0, nf)))
    layer = state_machine(NAME_JUMP_LAYER, [s0, s1, s2, s3], transitions(
        transition("SwimStart", 0, e_default_v, None, 5, LOCAL_WILDCARD | DISABLE_CONDITION)))

    landing = node("BSIsActiveModifier", variableBindingSet=binding_set(("bIsActive0", "bIsLanding")),
                   userData=UD_ISACTIVE, name="VPC_IsLanding", enable=True)

    wl = LOCAL_WILDCARD
    replace = [
        ("JumpDirectionalStart", 1, transition("JumpDirectionalStart", 14, e_reset_v, c_never, 0, wl | ALLOW_SELF)),
        ("JumpStandingStart", 0, transition("JumpStandingStart", 14, e_default_v, c_not_busy, 0, wl | ALLOW_SELF)),
        ("JumpFall", 2, transition("JumpFall", 14, e_fall, c_not_busy, 0, wl)),
        ("JumpFallDirectional", 3, transition("JumpFallDirectional", 14, e_fall, c_never, 0, wl)),
        ("JumpLand", 4, transition("JumpLand", 14, e_land, c_not_busy, 0, wl)),
        ("JumpLandDirectional", 5, transition("JumpLandDirectional", 14, e_landdir, c_never, 0, wl)),
    ]
    return dict(layer=layer, landing=landing,
                effect_edits=[("JumpBlendTransitionEffect", "selfTransitionMode", CONTINUE),
                              ("JumpBlendTransitionEffect", "eventMode", EV_PROCESS_ALL),
                              ("JumpFallBlend", "selfTransitionMode", CONTINUE),
                              ("JumpLandBlend", "selfTransitionMode", CONTINUE),
                              ("JumpLandDirectionalBlend", "selfTransitionMode", CONTINUE)],
                replace=[(ev, to, 0, 0, t, "Default_State") for ev, to, t in replace], remove=[])

def _jump_1p(R):
    e_land_end = effect("VPC_JumpLandEndBlend", CONTINUE, EV_PROCESS_ALL,
                        bindings=binding_set(("duration", "blendDefault")))

    e_start = effect("VPC_JumpStartBlend", CONTINUE, EV_PROCESS_ALL, 0.0,
                     bindings=binding_set(("bIsActive0", "bAnimationDriven")))
    e_default_v = effect("VPC_JumpDefaultBlend", BLEND, EV_DEFAULT, bindings=binding_set(("duration", "blendDefault")))
    e_fall = effect("VPC_JumpFallBlend", CONTINUE_IF_CYCLIC_BLEND_IF_ACYCLIC, EV_PROCESS_ALL, 0.5)
    e_land = effect("VPC_JumpLandBlend", CONTINUE_IF_CYCLIC_BLEND_IF_ACYCLIC, EV_PROCESS_ALL, 0.1)
    e_landdir = effect("VPC_JumpLandDirBlend", CONTINUE_IF_CYCLIC_BLEND_IF_ACYCLIC, EV_PROCESS_ALL, 0.1)
    c_not_busy = condition(NOT_BUSY_1P)
    c_busy = condition(BUSY_1P)

    x_speed = expressions("VPC_JumpSpeedZero", SPEED_ZERO)
    w_p, w_q = bone_weights(MASK_P_1P), bone_weights(MASK_Q_1P)
    c_r = blend_child(R, 1.0, 0.0, w_p)

    def h(label, gen):
        return blender(f"VPC_Jump{label}Mix", [c_r, blend_child(gen, 1.0, 1.0, w_q)])

    def z(label, vanilla):
        return modifier_generator(f"VPC_Jump{label}", x_speed, Anchor("hkbModifierGenerator", vanilla))

    states = [
        state("VPC_Ground", 0, R),
        state("VPC_Takeoff", 1, h("Takeoff", z("Takeoff", "JumpStanding_MG"))),
        state("VPC_TakeoffDir", 2, h("TakeoffDir", z("TakeoffDir", "JumpFastDirectional_MG"))),
        state("VPC_Fall", 3, h("Fall", z("Fall", "ModifierGenerator00"))),
        state("VPC_FallDir", 4, h("FallDir", z("FallDir", "ModifierGenerator04"))),
        state("VPC_Land", 5, h("Land", Anchor("hkbModifierGenerator", "JumpLand_MG")), enter=events("JumpDown")),
        state("VPC_LandDir", 6, h("LandDir", Anchor("hkbModifierGenerator", "ModifierGenerator03")),
              enter=events("JumpLandEnd", "JumpDown")),
    ]
    wl, ns = LOCAL_WILDCARD, LOCAL_WILDCARD | DISABLE_CONDITION
    layer = state_machine(NAME_JUMP_LAYER, states, transitions(
        transition("JumpLandEnd", 0, e_land_end, None, 5, ns | ALLOW_SELF),
        transition("JumpStandingStart", 1, e_start, None, 10, ns | ALLOW_SELF),
        transition("JumpDirectionalStart", 2, e_start, c_not_busy, 10, wl | ALLOW_SELF),
        transition("JumpDirectionalStart", 1, e_start, c_busy, 10, wl | ALLOW_SELF),
        transition("JumpFall", 3, e_fall, None, 0, ns),
        transition("JumpFallDirectional", 4, e_fall, c_not_busy, 0, wl),
        transition("JumpFallDirectional", 3, e_fall, c_busy, 0, wl),
        transition("JumpLand", 5, e_land, None, 0, ns),
        transition("JumpLandDirectional", 6, e_landdir, c_not_busy, 0, wl),
        transition("JumpLandDirectional", 5, e_landdir, c_busy, 0, wl),
        transition("SwimStart", 0, e_default_v, None, 5, ns)))

    remove = [("JumpDirectionalStart", 1, 0, 0), ("JumpStandingStart", 0, 0, 0), ("JumpLandEnd", 14, 0, 0),
              ("JumpLandEnd", 14, 0, 0), ("JumpLandEnd", 14, 0, 1), ("JumpLandEnd", 14, 0, 2), ("JumpFall", 2, 0, 0),
              ("JumpFallDirectional", 3, 0, 0), ("JumpLand", 4, 0, 0), ("JumpLandDirectional", 5, 0, 0)]
    return dict(layer=layer, landing=None, effect_edits=[], replace=[], remove=remove)

def lean_expressions(first_person, name=NAME_LEAN_EXPR):
    return expressions(name, _lean_lines(first_person))

def lean(first_person):

    x = lean_expressions(first_person)
    if not first_person:
        b_side = binding_set(("twistAngle", "fVPC_LeanSide"))
        b_fwd = binding_set(("twistAngle", "fVPC_LeanForward"))
        mods = [x,
                twist("VPC_LeanSideCOM", (4, 4), (0.0, 0.6, 0.0, 0.0), MODEL, b_side),
                twist("VPC_LeanSideSpine", (24, 26), (0.0, 0.4, 0.0, 0.0), MODEL, b_side),
                twist("VPC_LeanSideHead", (35, 36), (0.0, -0.4, 0.0, 0.0), MODEL,
                      binding_set(("twistAngle", "fVPC_LeanSide"), ("enable", "bVPC_HeadCounterLean"), enable_index=1)),
                twist("VPC_LeanFwdCOM", (4, 4), (-0.6, 0.0, 0.0, 0.0), MODEL, b_fwd),
                twist("VPC_LeanFwdSpine", (24, 26), (-0.4, 0.0, 0.0, 0.0), MODEL, b_fwd),
                twist("VPC_LeanFwdHead", (35, 36), (0.4, 0.0, 0.0, 0.0), MODEL,
                      binding_set(("twistAngle", "fVPC_LeanForward"), ("enable", "bVPC_HeadCounterLean"),
                                  enable_index=1))]
    else:
        b_t = binding_set(("twistAngle", "fVPC_Turn"))
        b_x = binding_set(("twistAngle", "fVPC_LeanX"))
        b_y = binding_set(("twistAngle", "fVPC_LeanY"))
        mods = [x,
                twist("VPC_LeanTurnRoot", (0, 0), (0.0, 0.6, 0.0, 0.0), LOCAL, b_t),
                twist("VPC_LeanTurnLook", (1, 1), (0.0, 1.0, 0.0, 0.0), LOCAL, b_t),
                twist("VPC_LeanTurnHead", (35, 36), (0.0, 1.0, 0.0, 0.0), LOCAL, b_t),
                twist("VPC_LeanXRoot", (0, 0), (0.0, 1.0, 0.0, 0.0), MODEL, b_x),
                twist("VPC_LeanXLook", (1, 1), (0.0, 1.0, 0.0, 0.0), MODEL, b_x),
                twist("VPC_LeanXCam", (97, 97), (0.0, 1.0, 0.0, 0.0), MODEL, b_x),
                twist("VPC_LeanYRoot", (0, 0), (-1.0, 0.0, 0.0, 0.0), MODEL, b_y),
                twist("VPC_LeanYLook", (1, 1), (-1.0, 0.0, 0.0, 0.0), MODEL, b_y),
                twist("VPC_LeanYCam", (97, 97), (-1.0, 0.0, 0.0, 0.0), MODEL, b_y),
                twist("VPC_NoiseX", (97, 97), (0.0, 1.0, -1.0, 0.0), MODEL, binding_set(("twistAngle", "fVPC_NoiseX"))),
                twist("VPC_NoiseY", (97, 97), (-1.0, 0.0, 0.0, 0.0), MODEL, binding_set(("twistAngle", "fVPC_NoiseY")))]
    return modifier_list(NAME_LEAN_LIST, mods)

def timing(first_person):

    return lean_expressions(first_person, NAME_JUMP_TIMING)
