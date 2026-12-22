# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Saruzoru

import json
import struct
import sys
from collections import OrderedDict

ENUMS = {
    "VariableMode": ["VARIABLE_MODE_DISCARD_WHEN_INACTIVE", "VARIABLE_MODE_MAINTAIN_VALUES_WHEN_INACTIVE"],
    "StartStateMode": ["START_STATE_MODE_DEFAULT", "START_STATE_MODE_SYNC", "START_STATE_MODE_RANDOM",
                       "START_STATE_MODE_CHOOSER"],
    "SMSelfTransitionMode": ["SELF_TRANSITION_MODE_NO_TRANSITION", "SELF_TRANSITION_MODE_TRANSITION_TO_START_STATE",
                             "SELF_TRANSITION_MODE_FORCE_TRANSITION_TO_START_STATE"],
    "PlaybackMode": ["MODE_SINGLE_PLAY", "MODE_LOOPING", "MODE_USER_CONTROLLED", "MODE_PING_PONG", "MODE_COUNT"],
    "BindingType": ["BINDING_TYPE_VARIABLE", "BINDING_TYPE_CHARACTER_PROPERTY"],
    "VariableType": {-1: "VARIABLE_TYPE_INVALID", 0: "VARIABLE_TYPE_BOOL", 1: "VARIABLE_TYPE_INT8",
                     2: "VARIABLE_TYPE_INT16", 3: "VARIABLE_TYPE_INT32", 4: "VARIABLE_TYPE_REAL",
                     5: "VARIABLE_TYPE_POINTER", 6: "VARIABLE_TYPE_VECTOR3", 7: "VARIABLE_TYPE_VECTOR4",
                     8: "VARIABLE_TYPE_QUATERNION"},
    "Role": ["ROLE_DEFAULT", "ROLE_FILE_NAME", "ROLE_BONE_INDEX", "ROLE_BONE_INDEX_MAP", "ROLE_EVENT_ID",
             "ROLE_VARIABLE_INDEX", "ROLE_ATTRIBUTE_INDEX", "ROLE_TIME"],
    "EndMode": ["END_MODE_NONE", "END_MODE_TRANSITION_UNTIL_END_OF_FROM_GENERATOR",
                "END_MODE_CAP_DURATION_AT_END_OF_FROM_GENERATOR"],
    "BlendCurve": ["BLEND_CURVE_SMOOTH", "BLEND_CURVE_LINEAR", "BLEND_CURVE_LINEAR_TO_SMOOTH",
                   "BLEND_CURVE_SMOOTH_TO_LINEAR"],
    "TESelfTransitionMode": ["SELF_TRANSITION_MODE_CONTINUE_IF_CYCLIC_BLEND_IF_ACYCLIC", "SELF_TRANSITION_MODE_CONTINUE",
                             "SELF_TRANSITION_MODE_RESET", "SELF_TRANSITION_MODE_BLEND"],
    "TEEventMode": ["EVENT_MODE_DEFAULT", "EVENT_MODE_PROCESS_ALL", "EVENT_MODE_IGNORE_FROM_GENERATOR",
                    "EVENT_MODE_IGNORE_TO_GENERATOR"],
    "ExpressionEventMode": ["EVENT_MODE_SEND_ONCE", "EVENT_MODE_SEND_ON_TRUE", "EVENT_MODE_SEND_ON_FALSE_TO_TRUE",
                            "EVENT_MODE_SEND_EVERY_FRAME_ONCE_TRUE"],
    "SetAngleMethod": ["LINEAR", "RAMPED"],
    "RotationAxisCoordinates": ["ROTATION_AXIS_IN_MODEL_COORDINATES", "ROTATION_AXIS_IN_LOCAL_COORDINATES"],
    "PoseMatchingMode": ["MODE_MATCH", "MODE_PLAY"],
    "EventRangeMode": ["EVENT_MODE_SEND_ON_ENTER_RANGE", "EVENT_MODE_SEND_WHEN_IN_RANGE"],
    "WorldFromModelMode": ["WORLD_FROM_MODEL_MODE_USE_OLD", "WORLD_FROM_MODEL_MODE_USE_INPUT",
                           "WORLD_FROM_MODEL_MODE_COMPUTE", "WORLD_FROM_MODEL_MODE_NONE",
                           "WORLD_FROM_MODEL_MODE_RAGDOLL"],
}
FLAGS = {
    "TransitionFlags": {1: "FLAG_USE_TRIGGER_INTERVAL", 2: "FLAG_USE_INITIATE_INTERVAL",
                        4: "FLAG_UNINTERRUPTIBLE_WHILE_PLAYING", 8: "FLAG_UNINTERRUPTIBLE_WHILE_DELAYED",
                        16: "FLAG_DELAY_STATE_CHANGE", 32: "FLAG_DISABLED",
                        64: "FLAG_DISALLOW_RETURN_TO_PREVIOUS_STATE", 128: "FLAG_DISALLOW_RANDOM_TRANSITION",
                        256: "FLAG_DISABLE_CONDITION", 512: "FLAG_ALLOW_SELF_TRANSITION_BY_TRANSITION_FROM_ANY_STATE",
                        1024: "FLAG_IS_GLOBAL_WILDCARD", 2048: "FLAG_IS_LOCAL_WILDCARD",
                        4096: "FLAG_FROM_NESTED_STATE_ID_IS_VALID", 8192: "FLAG_TO_NESTED_STATE_ID_IS_VALID",
                        16384: "FLAG_ABUT_AT_END_OF_FROM_GENERATOR"},
    "RoleFlags": {1: "FLAG_RAGDOLL", 2: "FLAG_NORMALIZED", 4: "FLAG_NOT_VARIABLE", 8: "FLAG_HIDDEN",
                  16: "FLAG_OUTPUT", 32: "FLAG_NOT_CHARACTER_PROPERTY"},
    "EventInfoFlags": {1: "FLAG_SILENT", 2: "FLAG_SYNC_POINT"},
    "BTEFlags": {1: "FLAG_IGNORE_FROM_WORLD_FROM_MODEL", 2: "FLAG_SYNC", 4: "FLAG_IGNORE_TO_WORLD_FROM_MODEL"},
    "BlenderFlags": {1: "FLAG_SYNC", 4: "FLAG_SMOOTH_GENERATOR_WEIGHTS",
                     8: "FLAG_DONT_DEACTIVATE_CHILDREN_WITH_ZERO_WEIGHTS", 16: "FLAG_PARAMETRIC_BLEND",
                     32: "FLAG_IS_PARAMETRIC_BLEND_CYCLIC", 64: "FLAG_FORCE_DENSE_POSE"},
}

PRIM = {
    "bool": (1, "<?"), "i8": (1, "<b"), "u8": (1, "<B"), "i16": (2, "<h"), "u16": (2, "<H"),
    "i32": (4, "<i"), "u32": (4, "<I"), "f32": (4, "<f"), "u64": (8, "<Q"),
    "vec4": (16, "<4f"), "quat": (16, "<4f"),
}
PTR_SIZE = 8
STR_SIZE = 8
ARR_SIZE = 16

EV = ("struct", "hkbEventProperty")

STRUCTS = {
    "hkbEventProperty": (0x10, [("id", "i32", 0x0), ("payload", "ptr", 0x8)]),
    "hkbEvent": (0x18, [("id", "i32", 0x0), ("payload", "ptr", 0x8)]),
    "hkbRoleAttribute": (0x4, [("role", ("enum", "i16", "Role"), 0x0), ("flags", ("flags", "i16", "RoleFlags"), 0x2)]),
    "hkbVariableInfo": (0x6, [("role", ("struct", "hkbRoleAttribute"), 0x0),
                              ("type", ("enum", "i8", "VariableType"), 0x4)]),
    "hkbEventInfo": (0x4, [("flags", ("flags", "u32", "EventInfoFlags"), 0x0)]),
    "hkbVariableValue": (0x4, [("value", "i32", 0x0)]),
    "hkbClipTrigger": (0x20, [("localTime", "f32", 0x0), ("event", EV, 0x8), ("relativeToEndOfClip", "bool", 0x18),
                              ("acyclic", "bool", 0x19), ("isAnnotation", "bool", 0x1A)]),
    "hkbStateMachineTimeInterval": (0x10, [("enterEventId", "i32", 0x0), ("exitEventId", "i32", 0x4),
                                           ("enterTime", "f32", 0x8), ("exitTime", "f32", 0xC)]),
    "hkbStateMachineTransitionInfo": (0x48, [
        ("triggerInterval", ("struct", "hkbStateMachineTimeInterval"), 0x0),
        ("initiateInterval", ("struct", "hkbStateMachineTimeInterval"), 0x10),
        ("transition", "ptr", 0x20), ("condition", "ptr", 0x28), ("eventId", "i32", 0x30),
        ("toStateId", "i32", 0x34), ("fromNestedStateId", "i32", 0x38), ("toNestedStateId", "i32", 0x3C),
        ("priority", "i16", 0x40), ("flags", ("flags", "i16", "TransitionFlags"), 0x42)]),

    "hkbEventRangeData": (0x20, [("upperBound", "f32", 0x0), ("event", EV, 0x8),
                                 ("eventMode", ("enum", "i8", "EventRangeMode"), 0x18)]),
    "hkbVariableBindingSetBinding": (0x28, [("memberPath", "str", 0x0), ("variableIndex", "i32", 0x1C),
                                            ("bitIndex", "i8", 0x20),
                                            ("bindingType", ("enum", "i8", "BindingType"), 0x21)]),
    "hkbExpressionData": (0x18, [("expression", "str", 0x0), ("assignmentVariableIndex", "i32", 0x8),
                                 ("assignmentEventIndex", "i32", 0xC),
                                 ("eventMode", ("enum", "i8", "ExpressionEventMode"), 0x10)]),
    "hkRootLevelContainerNamedVariant": (0x18, [("name", "str", 0x0), ("className", "str", 0x8),
                                                ("variant", "ptr", 0x10)]),
    "BSLookAtModifierBoneData": (0x40, [("index", "i16", 0x0), ("fwdAxisLS", "vec4", 0x10),
                                        ("limitAngleDegrees", "f32", 0x20), ("onGain", "f32", 0x24),
                                        ("offGain", "f32", 0x28), ("enabled", "bool", 0x2C)]),
    "hkbFootIkGains": (0x30, [(n, "f32", 4 * i) for i, n in enumerate((
        "onOffGain", "groundAscendingGain", "groundDescendingGain", "footPlantedGain", "footRaisedGain",
        "footUnlockGain", "worldFromModelFeedbackGain", "errorUpDownBias", "alignWorldFromModelGain",
        "hipOrientationGain", "maxKneeAngleDifference", "ankleOrientationGain"))]),
    "hkbFootIkControlData": (0x30, [("gains", ("struct", "hkbFootIkGains"), 0x0)]),
    "hkbFootIkControlsModifierLeg": (0x30, [("groundPosition", "vec4", 0x0), ("ungroundedEvent", EV, 0x10),
                                            ("verticalError", "f32", 0x20), ("hitSomething", "bool", 0x24),
                                            ("isPlantedMS", "bool", 0x25)]),
    "hkaKeyFrameHierarchyUtilityControlData": (0x30, [(n, "f32", 4 * i) for i, n in enumerate((
        "hierarchyGain", "velocityDamping", "accelerationGain", "velocityGain", "positionGain",
        "positionMaxLinearVelocity", "positionMaxAngularVelocity", "snapGain", "snapMaxLinearVelocity",
        "snapMaxAngularVelocity", "snapMaxLinearDistance", "snapMaxAngularDistance"))]),
    "hkbRigidBodyRagdollControlData": (0x40, [
        ("keyFrameHierarchyControlData", ("struct", "hkaKeyFrameHierarchyUtilityControlData"), 0x0),
        ("durationToBlend", "f32", 0x30)]),
    "hkbPoweredRagdollControlData": (0x20, [(n, "f32", 4 * i) for i, n in enumerate((
        "maxForce", "tau", "damping", "proportionalRecoveryVelocity", "constantRecoveryVelocity"))]),
    "hkbWorldFromModelModeData": (0x8, [("poseMatchingBone0", "i16", 0x0), ("poseMatchingBone1", "i16", 0x2),
                                        ("poseMatchingBone2", "i16", 0x4),
                                        ("mode", ("enum", "i8", "WorldFromModelMode"), 0x6)]),
    "hkbKeyframeBonesModifierKeyframeInfo": (0x30, [("keyframedPosition", "vec4", 0x0),
                                                    ("keyframedRotation", "quat", 0x10),
                                                    ("boneIndex", "i16", 0x20), ("isValid", "bool", 0x22)]),
    "hkbCharacterDataCharacterControllerInfo": (0x18, [("capsuleHeight", "f32", 0x0), ("capsuleRadius", "f32", 0x4),
                                                       ("collisionFilterInfo", "u32", 0x8),
                                                       ("characterControllerCinfo", "ptr", 0x10)]),
    "hkbFootIkDriverInfoLeg": (0x60, [("kneeAxisLS", "vec4", 0x10), ("footEndLS", "vec4", 0x20),
                                      ("footPlantedAnkleHeightMS", "f32", 0x30),
                                      ("footRaisedAnkleHeightMS", "f32", 0x34), ("maxAnkleHeightMS", "f32", 0x38),
                                      ("minAnkleHeightMS", "f32", 0x3C), ("maxKneeAngleDegrees", "f32", 0x40),
                                      ("minKneeAngleDegrees", "f32", 0x44), ("maxAnkleAngleDegrees", "f32", 0x48),
                                      ("hipIndex", "i16", 0x4C), ("kneeIndex", "i16", 0x4E),
                                      ("ankleIndex", "i16", 0x50)]),
}

BINDABLE = [("variableBindingSet", "ptr", 0x10)]
NODE = BINDABLE + [("userData", "u64", 0x30), ("name", "str", 0x38)]
MODIFIER = NODE + [("enable", "bool", 0x48)]
BLENDER = NODE + [("referencePoseWeightThreshold", "f32", 0x48), ("blendParameter", "f32", 0x4C),
                  ("minCyclicBlendParameter", "f32", 0x50), ("maxCyclicBlendParameter", "f32", 0x54),
                  ("indexOfSyncMasterChild", "i16", 0x58), ("flags", ("flags", "i16", "BlenderFlags"), 0x5A),
                  ("subtractLastChild", "bool", 0x5C), ("children", ("arr", "ptr"), 0x60)]

LAYOUTS = {
    "hkRootLevelContainer": (0x10, [("namedVariants", ("arr", ("struct", "hkRootLevelContainerNamedVariant")), 0x0)]),
    "hkbBehaviorGraph": (0x130, NODE + [("variableMode", ("enum", "i8", "VariableMode"), 0x48),
                                        ("rootGenerator", "ptr", 0x80), ("data", "ptr", 0x88)]),
    "hkbBehaviorGraphData": (0x80, [("attributeDefaults", ("arr", "f32"), 0x10),
                                    ("variableInfos", ("arr", ("struct", "hkbVariableInfo")), 0x20),
                                    ("characterPropertyInfos", ("arr", ("struct", "hkbVariableInfo")), 0x30),
                                    ("eventInfos", ("arr", ("struct", "hkbEventInfo")), 0x40),
                                    ("wordMinVariableValues", ("arr", ("struct", "hkbVariableValue")), 0x50),
                                    ("wordMaxVariableValues", ("arr", ("struct", "hkbVariableValue")), 0x60),
                                    ("variableInitialValues", "ptr", 0x70), ("stringData", "ptr", 0x78)]),
    "hkbBehaviorGraphStringData": (0x50, [("eventNames", ("arr", "str"), 0x10), ("attributeNames", ("arr", "str"), 0x20),
                                          ("variableNames", ("arr", "str"), 0x30),
                                          ("characterPropertyNames", ("arr", "str"), 0x40)]),
    "hkbVariableValueSet": (0x40, [("wordVariableValues", ("arr", ("struct", "hkbVariableValue")), 0x10),
                                   ("quadVariableValues", ("arr", "vec4"), 0x20),
                                   ("variantVariableValues", ("arr", "ptr"), 0x30)]),
    "hkbVariableBindingSet": (0x28, [("bindings", ("arr", ("struct", "hkbVariableBindingSetBinding")), 0x10),
                                     ("indexOfBindingToEnable", "i32", 0x20)]),
    "hkbStateMachine": (0x110, NODE + [
        ("eventToSendWhenStateOrTransitionChanges", ("struct", "hkbEvent"), 0x48),
        ("startStateChooser", "ptr", 0x60), ("startStateId", "i32", 0x68),
        ("returnToPreviousStateEventId", "i32", 0x6C), ("randomTransitionEventId", "i32", 0x70),
        ("transitionToNextHigherStateEventId", "i32", 0x74), ("transitionToNextLowerStateEventId", "i32", 0x78),
        ("syncVariableIndex", "i32", 0x7C), ("wrapAroundStateId", "bool", 0x84),
        ("maxSimultaneousTransitions", "i8", 0x85), ("startStateMode", ("enum", "u8", "StartStateMode"), 0x86),
        ("selfTransitionMode", ("enum", "u8", "SMSelfTransitionMode"), 0x87),
        ("states", ("arr", "ptr"), 0x90), ("wildcardTransitions", "ptr", 0xA0)]),
    "hkbStateMachineStateInfo": (0x78, BINDABLE + [
        ("listeners", ("arr", "ptr"), 0x30), ("enterNotifyEvents", "ptr", 0x40), ("exitNotifyEvents", "ptr", 0x48),
        ("transitions", "ptr", 0x50), ("generator", "ptr", 0x58), ("name", "str", 0x60), ("stateId", "i32", 0x68),
        ("probability", "f32", 0x6C), ("enable", "bool", 0x70)]),
    "hkbStateMachineEventPropertyArray": (0x20, [("events", ("arr", EV), 0x10)]),
    "hkbStateMachineTransitionInfoArray": (0x20, [("transitions", ("arr", ("struct", "hkbStateMachineTransitionInfo")), 0x10)]),
    "hkbClipTriggerArray": (0x20, [("triggers", ("arr", ("struct", "hkbClipTrigger")), 0x10)]),
    "hkbExpressionCondition": (0x20, [("expression", "str", 0x10)]),
    "hkbStringEventPayload": (0x18, [("data", "str", 0x10)]),
    "hkbExpressionDataArray": (0x20, [("expressionsData", ("arr", ("struct", "hkbExpressionData")), 0x10)]),
    "hkbBoneWeightArray": (0x40, BINDABLE + [("boneWeights", ("arr", "f32"), 0x30)]),
    "hkbBoneIndexArray": (0x40, BINDABLE + [("boneIndices", ("arr", "i16"), 0x30)]),
    "hkbClipGenerator": (0x110, NODE + [
        ("animationName", "str", 0x48), ("triggers", "ptr", 0x50), ("cropStartAmountLocalTime", "f32", 0x58),
        ("cropEndAmountLocalTime", "f32", 0x5C), ("startTime", "f32", 0x60), ("playbackSpeed", "f32", 0x64),
        ("enforcedDuration", "f32", 0x68), ("userControlledTimeFraction", "f32", 0x6C),
        ("animationBindingIndex", "i16", 0x70), ("mode", ("enum", "i8", "PlaybackMode"), 0x72),
        ("flags", "i8", 0x73)]),
    "hkbBlenderGenerator": (0xA0, BLENDER),
    "hkbBlenderGeneratorChild": (0x50, BINDABLE + [("generator", "ptr", 0x30), ("boneWeights", "ptr", 0x38),
                                                  ("weight", "f32", 0x40), ("worldFromModelWeight", "f32", 0x44)]),
    "hkbPoseMatchingGenerator": (0xF0, BLENDER + [
        ("worldFromModelRotation", "quat", 0xA0), ("blendSpeed", "f32", 0xB0), ("minSpeedToSwitch", "f32", 0xB4),
        ("minSwitchTimeNoError", "f32", 0xB8), ("minSwitchTimeFullError", "f32", 0xBC),
        ("startPlayingEventId", "i32", 0xC0), ("startMatchingEventId", "i32", 0xC4), ("rootBoneIndex", "i16", 0xC8),
        ("otherBoneIndex", "i16", 0xCA), ("anotherBoneIndex", "i16", 0xCC), ("pelvisIndex", "i16", 0xCE),
        ("mode", ("enum", "i8", "PoseMatchingMode"), 0xD0)]),
    "hkbManualSelectorGenerator": (0x60, NODE + [("generators", ("arr", "ptr"), 0x48),
                                                 ("selectedGeneratorIndex", "i8", 0x58),
                                                 ("currentGeneratorIndex", "i8", 0x59)]),
    "hkbModifierGenerator": (0x58, NODE + [("modifier", "ptr", 0x48), ("generator", "ptr", 0x50)]),
    "hkbBehaviorReferenceGenerator": (0x58, NODE + [("behaviorName", "str", 0x48)]),
    "hkbBlendingTransitionEffect": (0x90, NODE + [
        ("selfTransitionMode", ("enum", "i8", "TESelfTransitionMode"), 0x48),
        ("eventMode", ("enum", "i8", "TEEventMode"), 0x49), ("duration", "f32", 0x50),
        ("toGeneratorStartTimeFraction", "f32", 0x54), ("flags", ("flags", "u16", "BTEFlags"), 0x58),
        ("endMode", ("enum", "i8", "EndMode"), 0x5A), ("blendCurve", ("enum", "i8", "BlendCurve"), 0x5B)]),
    "BSiStateTaggingGenerator": (0x60, NODE + [("pDefaultGenerator", "ptr", 0x50), ("iStateToSetAs", "i32", 0x58),
                                               ("iPriority", "i32", 0x5C)]),
    "BSBoneSwitchGenerator": (0x70, NODE + [("pDefaultGenerator", "ptr", 0x50), ("ChildrenA", ("arr", "ptr"), 0x58)]),
    "BSBoneSwitchGeneratorBoneData": (0x40, BINDABLE + [("pGenerator", "ptr", 0x30), ("spBoneWeight", "ptr", 0x38)]),
    "BSOffsetAnimationGenerator": (0xB0, NODE + [("pDefaultGenerator", "ptr", 0x50),
                                                 ("pOffsetClipGenerator", "ptr", 0x60), ("fOffsetVariable", "f32", 0x68),
                                                 ("fOffsetRangeStart", "f32", 0x6C), ("fOffsetRangeEnd", "f32", 0x70)]),
    "BSCyclicBlendTransitionGenerator": (0xB0, NODE + [
        ("pBlenderGenerator", "ptr", 0x50), ("EventToFreezeBlendValue", EV, 0x58), ("EventToCrossBlend", EV, 0x68),
        ("fBlendParameter", "f32", 0x78), ("fTransitionDuration", "f32", 0x7C),
        ("eBlendCurve", ("enum", "i8", "BlendCurve"), 0x80)]),
    "BSSynchronizedClipGenerator": (0x130, NODE + [
        ("pClipGenerator", "ptr", 0x50), ("SyncAnimPrefix", "str", 0x58), ("bSyncClipIgnoreMarkPlacement", "bool", 0x60),
        ("fGetToMarkTime", "f32", 0x64), ("fMarkErrorThreshold", "f32", 0x68), ("bLeadCharacter", "bool", 0x6C),
        ("bReorientSupportChar", "bool", 0x6D), ("bApplyMotionFromRoot", "bool", 0x6E),
        ("sAnimationBindingIndex", "i16", 0x128)]),
    "hkbEventsFromRangeModifier": (0x70, MODIFIER + [("inputValue", "f32", 0x50), ("lowerBound", "f32", 0x54),
                                                    ("eventRanges", "ptr", 0x58)]),
    "hkbEventRangeDataArray": (0x20, [("eventData", ("arr", ("struct", "hkbEventRangeData")), 0x10)]),
    "hkbModifierList": (0x60, MODIFIER + [("modifiers", ("arr", "ptr"), 0x50)]),
    "hkbEvaluateExpressionModifier": (0x70, MODIFIER + [("expressions", "ptr", 0x50)]),
    "BSIsActiveModifier": (0x60, MODIFIER + [(f"b{'Invert' if k % 2 else 'Is'}Active{k // 2}", "bool", 0x50 + k)
                                             for k in range(10)]),
    "BSEventOnDeactivateModifier": (0x60, MODIFIER + [("event", EV, 0x50)]),
    "BSEventOnFalseToTrueModifier": (0xA0, MODIFIER + [
        ("bEnableEvent1", "bool", 0x50), ("bVariableToTest1", "bool", 0x51), ("EventToSend1", EV, 0x58),
        ("bEnableEvent2", "bool", 0x68), ("bVariableToTest2", "bool", 0x69), ("EventToSend2", EV, 0x70),
        ("bEnableEvent3", "bool", 0x80), ("bVariableToTest3", "bool", 0x81), ("EventToSend3", EV, 0x88)]),
    "hkbEventDrivenModifier": (0x68, MODIFIER + [("modifier", "ptr", 0x50), ("activateEventId", "i32", 0x58),
                                                 ("deactivateEventId", "i32", 0x5C), ("activeByDefault", "bool", 0x60)]),
    "hkbTwistModifier": (0x90, MODIFIER + [
        ("axisOfRotation", "vec4", 0x50), ("twistAngle", "f32", 0x60), ("startBoneIndex", "i16", 0x64),
        ("endBoneIndex", "i16", 0x66), ("setAngleMethod", ("enum", "i8", "SetAngleMethod"), 0x68),
        ("rotationAxisCoordinates", ("enum", "i8", "RotationAxisCoordinates"), 0x69), ("isAdditive", "bool", 0x6A)]),
    "hkbTimerModifier": (0x70, MODIFIER + [("alarmTimeSeconds", "f32", 0x50), ("alarmEvent", EV, 0x58)]),
    "hkbDampingModifier": (0xC0, MODIFIER + [
        ("kP", "f32", 0x50), ("kI", "f32", 0x54), ("kD", "f32", 0x58), ("enableScalarDamping", "bool", 0x5C),
        ("enableVectorDamping", "bool", 0x5D), ("rawValue", "f32", 0x60), ("dampedValue", "f32", 0x64),
        ("rawVector", "vec4", 0x70), ("dampedVector", "vec4", 0x80), ("vecErrorSum", "vec4", 0x90),
        ("vecPreviousError", "vec4", 0xA0), ("errorSum", "f32", 0xB0), ("previousError", "f32", 0xB4)]),
    "BSInterpValueModifier": (0x68, MODIFIER + [("source", "f32", 0x50), ("target", "f32", 0x54),
                                                ("result", "f32", 0x58), ("gain", "f32", 0x5C)]),
    "BSSpeedSamplerModifier": (0x60, MODIFIER + [("state", "i32", 0x50), ("direction", "f32", 0x54),
                                                 ("goalSpeed", "f32", 0x58), ("speedOut", "f32", 0x5C)]),
    "BSModifyOnceModifier": (0x68, MODIFIER + [("pOnActivateModifier", "ptr", 0x50),
                                               ("pOnDeactivateModifier", "ptr", 0x60)]),
    "BSDirectAtModifier": (0xE0, MODIFIER + [
        ("directAtTarget", "bool", 0x50), ("sourceBoneIndex", "i16", 0x52), ("startBoneIndex", "i16", 0x54),
        ("endBoneIndex", "i16", 0x56), ("limitHeadingDegrees", "f32", 0x58), ("limitPitchDegrees", "f32", 0x5C),
        ("offsetHeadingDegrees", "f32", 0x60), ("offsetPitchDegrees", "f32", 0x64), ("onGain", "f32", 0x68),
        ("offGain", "f32", 0x6C), ("targetLocation", "vec4", 0x70), ("userInfo", "u32", 0x80),
        ("directAtCamera", "bool", 0x84), ("directAtCameraX", "f32", 0x88), ("directAtCameraY", "f32", 0x8C),
        ("directAtCameraZ", "f32", 0x90), ("active", "bool", 0x94), ("currentHeadingOffset", "f32", 0x98),
        ("currentPitchOffset", "f32", 0x9C)]),
    "BSLookAtModifier": (0xE0, MODIFIER + [
        ("lookAtTarget", "bool", 0x50), ("bones", ("arr", ("struct", "BSLookAtModifierBoneData")), 0x58),
        ("eyeBones", ("arr", ("struct", "BSLookAtModifierBoneData")), 0x68), ("limitAngleDegrees", "f32", 0x78),
        ("limitAngleThresholdDegrees", "f32", 0x7C), ("continueLookOutsideOfLimit", "bool", 0x80),
        ("onGain", "f32", 0x84), ("offGain", "f32", 0x88), ("useBoneGains", "bool", 0x8C),
        ("targetLocation", "vec4", 0x90), ("targetOutsideLimits", "bool", 0xA0), ("targetOutOfLimitEvent", EV, 0xA8),
        ("lookAtCamera", "bool", 0xB8), ("lookAtCameraX", "f32", 0xBC), ("lookAtCameraY", "f32", 0xC0),
        ("lookAtCameraZ", "f32", 0xC4)]),
    "BSRagdollContactListenerModifier": (0x88, MODIFIER + [("contactEvent", EV, 0x58), ("bones", "ptr", 0x68)]),
    "hkbGetUpModifier": (0x80, MODIFIER + [("groundNormal", "vec4", 0x50), ("duration", "f32", 0x60),
                                           ("alignWithGroundDuration", "f32", 0x64), ("rootBoneIndex", "i16", 0x68),
                                           ("otherBoneIndex", "i16", 0x6A), ("anotherBoneIndex", "i16", 0x6C)]),
    "hkbKeyframeBonesModifier": (0x68, MODIFIER + [
        ("keyframeInfo", ("arr", ("struct", "hkbKeyframeBonesModifierKeyframeInfo")), 0x50),
        ("keyframedBonesList", "ptr", 0x60)]),
    "hkbRotateCharacterModifier": (0x80, MODIFIER + [("degreesPerSecond", "f32", 0x50), ("speedMultiplier", "f32", 0x54),
                                                     ("axisOfRotation", "vec4", 0x60)]),
    "hkbFootIkControlsModifier": (0xB0, MODIFIER + [
        ("controlData", ("struct", "hkbFootIkControlData"), 0x50),
        ("legs", ("arr", ("struct", "hkbFootIkControlsModifierLeg")), 0x80),
        ("errorOutTranslation", "vec4", 0x90), ("alignWithGroundRotation", "quat", 0xA0)]),
    "hkbRigidBodyRagdollControlsModifier": (0xA0, MODIFIER + [
        ("controlData", ("struct", "hkbRigidBodyRagdollControlData"), 0x50), ("bones", "ptr", 0x90)]),
    "hkbPoweredRagdollControlsModifier": (0x90, MODIFIER + [
        ("controlData", ("struct", "hkbPoweredRagdollControlData"), 0x50), ("bones", "ptr", 0x70),
        ("worldFromModelModeData", ("struct", "hkbWorldFromModelModeData"), 0x78), ("boneWeights", "ptr", 0x80)]),
    "hkbCharacterData": (0xB0, [
        ("characterControllerInfo", ("struct", "hkbCharacterDataCharacterControllerInfo"), 0x10),
        ("modelUpMS", "vec4", 0x30), ("modelForwardMS", "vec4", 0x40), ("modelRightMS", "vec4", 0x50),
        ("characterPropertyInfos", ("arr", ("struct", "hkbVariableInfo")), 0x60),
        ("numBonesPerLod", ("arr", "i32"), 0x70), ("characterPropertyValues", "ptr", 0x80),
        ("footIkDriverInfo", "ptr", 0x88), ("handIkDriverInfo", "ptr", 0x90), ("stringData", "ptr", 0x98),
        ("mirroredSkeletonInfo", "ptr", 0xA0), ("scale", "f32", 0xA8)]),
    "hkbCharacterStringData": (0xC0, [
        ("deformableSkinNames", ("arr", "str"), 0x10), ("rigidSkinNames", ("arr", "str"), 0x20),
        ("animationNames", ("arr", "str"), 0x30), ("animationFilenames", ("arr", "str"), 0x40),
        ("characterPropertyNames", ("arr", "str"), 0x50), ("retargetingSkeletonMapperFilenames", ("arr", "str"), 0x60),
        ("lodNames", ("arr", "str"), 0x70), ("mirroredSyncPointSubstringsA", ("arr", "str"), 0x80),
        ("mirroredSyncPointSubstringsB", ("arr", "str"), 0x90), ("name", "str", 0xA0), ("rigName", "str", 0xA8),
        ("ragdollName", "str", 0xB0), ("behaviorFilename", "str", 0xB8)]),
    "hkbMirroredSkeletonInfo": (0x30, [("mirrorAxis", "vec4", 0x10), ("bonePairMap", ("arr", "i16"), 0x20)]),
    "hkbFootIkDriverInfo": (0x48, [
        ("legs", ("arr", ("struct", "hkbFootIkDriverInfoLeg")), 0x10), ("raycastDistanceUp", "f32", 0x20),
        ("raycastDistanceDown", "f32", 0x24), ("originalGroundHeightMS", "f32", 0x28), ("verticalOffset", "f32", 0x2C),
        ("collisionFilterInfo", "u32", 0x30), ("forwardAlignFraction", "f32", 0x34),
        ("sidewaysAlignFraction", "f32", 0x38), ("sidewaysSampleWidth", "f32", 0x3C),
        ("lockFeetWhenPlanted", "bool", 0x40), ("useCharacterUpVector", "bool", 0x41),
        ("isQuadrupedNarrow", "bool", 0x42)]),
}

def type_size(t):
    if isinstance(t, str):
        if t in PRIM:
            return PRIM[t][0]
        return {"ptr": PTR_SIZE, "str": STR_SIZE}[t]
    kind = t[0]
    if kind in ("enum", "flags"):
        return PRIM[t[1]][0]
    if kind == "arr":
        return ARR_SIZE
    if kind == "struct":
        return STRUCTS[t[1]][0]
    raise KeyError(t)

class Ref(int):

    def __repr__(self):
        return f"@{int(self):#x}"

class Packfile:
    MAGIC = (0x57E0E057, 0x10C0C010)

    def __init__(self, data, path=None):
        self.d = d = data
        self.path = path
        m0, m1, user_tag, fver = struct.unpack_from("<4i", d, 0)
        if (m0 & 0xFFFFFFFF, m1 & 0xFFFFFFFF) != self.MAGIC:
            raise ValueError("not a Havok packfile")
        self.file_version = fver
        self.layout_rules = tuple(d[0x10:0x14])
        (self.num_sections, self.contents_section_index, self.contents_section_offset,
         self.contents_classname_section_index, self.contents_classname_section_offset) = struct.unpack_from("<5i", d, 0x14)
        self.contents_version = d[0x28:0x38].split(b"\0")[0].decode("latin1")
        self.flags, self.pad = struct.unpack_from("<2i", d, 0x38)
        if self.file_version != 8 or self.layout_rules != (8, 1, 0, 1):
            raise ValueError(f"unsupported packfile version {self.file_version} rules {self.layout_rules}")

        self.sections = []
        for s in range(self.num_sections):
            h = 0x40 + s * 0x30
            tag = d[h:h + 19].split(b"\0")[0].decode("latin1")
            vals = struct.unpack_from("<7I", d, h + 20)
            self.sections.append(dict(tag=tag, start=vals[0], local=vals[1], glob=vals[2], virt=vals[3],
                                      exports=vals[4], imports=vals[5], end=vals[6], header=h))
        self.sec = {s["tag"]: s for s in self.sections}
        self.data_index = next(i for i, s in enumerate(self.sections) if s["tag"] == "__data__")
        self.cn_index = next(i for i, s in enumerate(self.sections) if s["tag"] == "__classnames__")
        self._parse_classnames()
        self._parse_fixups()

    @classmethod
    def load(cls, path):
        with open(path, "rb") as fh:
            return cls(fh.read(), path)

    def _parse_classnames(self):
        s = self.sec["__classnames__"]
        d, pos, end = self.d, s["start"], s["start"] + s["local"]
        self.classnames = {}
        while pos + 5 <= end:
            sig = struct.unpack_from("<I", d, pos)[0]
            if sig == 0xFFFFFFFF or d[pos + 4] != 0x09:
                break
            e = d.index(b"\0", pos + 5)
            self.classnames[pos + 5 - s["start"]] = (d[pos + 5:e].decode("latin1"), sig)
            pos = e + 1

    def _parse_fixups(self):
        d = self.d
        s = self.sec["__data__"]
        S = self.S = s["start"]
        self.data_len = s["local"]
        self.local = {}
        for o in range(S + s["local"], S + s["glob"] - 7, 8):
            a, b = struct.unpack_from("<2I", d, o)
            if a != 0xFFFFFFFF:
                self.local[a] = b
        self.glob = {}
        for o in range(S + s["glob"], S + s["virt"] - 11, 12):
            a, sec, b = struct.unpack_from("<3I", d, o)
            if a != 0xFFFFFFFF:
                if sec != self.data_index:
                    raise ValueError("global fixup into another section is not supported")
                self.glob[a] = b
        self.objects = OrderedDict()
        self.signatures = {}
        for o in range(S + s["virt"], S + s["exports"] - 11, 12):
            a, sec, b = struct.unpack_from("<3I", d, o)
            if a != 0xFFFFFFFF:
                name, sig = self.classnames[b]
                self.objects[a] = name
                self.signatures[name] = sig
        starts = list(self.objects)
        self.extent = {o: (starts[i + 1] if i + 1 < len(starts) else self.data_len) for i, o in enumerate(starts)}

        self.root = self.contents_section_offset

        self.shift = 8 if (self.root + 8 in self.local and self.root not in self.local) else 0

    def prim(self, t, o):
        size, fmt = PRIM[t]
        v = struct.unpack_from(fmt, self.d, self.S + o)
        return list(v) if len(v) > 1 else v[0]

    def cstr(self, o):
        a = self.S + o
        e = self.d.index(b"\0", a)
        return self.d[a:e].decode("latin1")

    def read(self, t, o, used):
        if isinstance(t, str):
            if t == "ptr":
                if o in self.glob:
                    used.add(("g", o))
                    return Ref(self.glob[o])
                if struct.unpack_from("<Q", self.d, self.S + o)[0] != 0:
                    raise ValueError(f"non-null pointer without fixup at {o:#x}")
                return None
            if t == "str":
                if o in self.local:
                    used.add(("l", o))
                    return self.cstr(self.local[o])
                return None
            return self.prim(t, o)
        kind = t[0]
        if kind in ("enum", "flags"):
            return self.prim(t[1], o)
        if kind == "struct":
            size, members = STRUCTS[t[1]]
            return OrderedDict((n, self.read(mt, o + mo, used)) for n, mt, mo in members)
        if kind == "arr":
            n = struct.unpack_from("<i", self.d, self.S + o + 8)[0]
            if o in self.local:
                used.add(("l", o))
                base = self.local[o]
            else:
                if n:
                    raise ValueError(f"array of {n} without data at {o:#x}")
                return []
            es = type_size(t[1])
            return [self.read(t[1], base + k * es, used) for k in range(n)]
        raise KeyError(t)

    def decode(self, off, used=None):
        cls = self.objects[off]
        if cls not in LAYOUTS:
            raise KeyError(f"no layout for {cls}")
        if used is None:
            used = set()
        return OrderedDict((n, self.read(t, off + o + self.shift, used)) for n, t, o in LAYOUTS[cls][1])

    def decode_all(self):
        return OrderedDict((o, self.decode(o)) for o in self.objects)

    def check(self):
        problems = []
        used_all = set()
        for off, cls in self.objects.items():
            used = set()
            try:
                self.decode(off, used)
            except Exception as exc:
                problems.append(f"{cls}@{off:#x}: {exc}")
                continue
            end = self.extent[off]
            for kind, src in used:
                if not off <= src < end:
                    problems.append(f"{cls}@{off:#x}: member data at {src:#x} outside the object extent")
            used_all |= used
            size = LAYOUTS[cls][0] + self.shift
            for src in self.glob:
                if off <= src < off + size and ("g", src) not in used:
                    problems.append(f"{cls}@{off:#x}: unexplained pointer at +{src - off:#x}")
            for src in self.local:
                if off <= src < off + size and ("l", src) not in used:
                    problems.append(f"{cls}@{off:#x}: unexplained local fixup at +{src - off:#x}")
        missing_g = [s for s in self.glob if ("g", s) not in used_all]
        missing_l = [s for s in self.local if ("l", s) not in used_all]
        if missing_g:
            problems.append(f"{len(missing_g)} global fixups not consumed, first {missing_g[:5]}")
        if missing_l:
            problems.append(f"{len(missing_l)} local fixups not consumed, first {missing_l[:5]}")
        for off, tgt in self.glob.items():
            if tgt not in self.objects:
                problems.append(f"pointer at {off:#x} -> {tgt:#x} is not an object start")
        return problems

    def find(self, cls):
        return [o for o, c in self.objects.items() if c == cls]

    def string_data(self):

        sd = self.find("hkbBehaviorGraphStringData")
        if not sd:
            return None
        v = self.decode(sd[0])
        return dict(events=v["eventNames"], variables=v["variableNames"], attributes=v["attributeNames"],
                    properties=v["characterPropertyNames"])

def _json(v):
    if isinstance(v, Ref):
        return f"@{int(v):#x}"
    if isinstance(v, dict):
        return {k: _json(x) for k, x in v.items()}
    if isinstance(v, list):
        return [_json(x) for x in v]
    if isinstance(v, float):
        return float(f"{v:.7g}")
    return v

def main(argv):
    if len(argv) < 2:
        raise SystemExit("missing arguments")
    cmd = argv[1]
    if cmd == "check":
        bad = 0
        for p in argv[2:]:
            pf = Packfile.load(p)
            probs = pf.check()
            classes = {}
            for c in pf.objects.values():
                classes[c] = classes.get(c, 0) + 1
            print(f"{p}: {len(pf.objects)} objects, {len(classes)} classes, {len(pf.local)} local / "
                  f"{len(pf.glob)} global fixups, {len(probs)} problems")
            for x in probs[:20]:
                print("   ", x)
            bad += bool(probs)
        sys.exit(1 if bad else 0)
    elif cmd == "dump":
        pf = Packfile.load(argv[2])
        out = OrderedDict()
        for o, c in pf.objects.items():
            out[f"@{o:#x}"] = OrderedDict([("class", c)] + list(_json(pf.decode(o)).items()))
        text = json.dumps(out, indent=1)
        if len(argv) > 3:
            with open(argv[3], "w", encoding="utf-8") as fh:
                fh.write(text)
        else:
            print(text)
    elif cmd == "layout":
        for c, (size, members) in sorted(LAYOUTS.items()):
            print(f"{c} size {size:#x}")
            for n, t, o in members:
                print(f"   +{o:#05x} {n}: {t}")
    else:
        raise SystemExit("missing arguments")

if __name__ == "__main__":
    main(sys.argv)
