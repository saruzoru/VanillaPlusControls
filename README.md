# Vanilla Plus Controls

SKSE plugin for movement, dodging, target lock, melee combat, riding, swimming and beast forms in Skyrim Special Edition and Anniversary Edition. No scripts or behavior generation required.

[Download the complete mod](https://github.com/saruzoru/VanillaPlusControls/releases/latest). The source tree contains the plugin code and build tools.

Grip switching is experimental and defaults to off. First-person views for horseback, Vampire Lord and werewolf are on by default. Werebears use the werewolf setting. On horseback the camera follows the rider's eyes while Skyrim runs the usual third-person controls and animations. In F1 under Riding & forms, adjust Rider camera forward to move the viewpoint. The default is 5. Head turn limit sets how far you can look to each side. The default is 90. While the horse moves it is never more than 90.

On a horse Attack strikes to the right and Block to the left. Hold one to charge the blow, also when you press it during the blow before. Hold both together to guard with a shield, torch or melee weapon. The other hand holds the reins.

Enable Beast head camera and choose werewolf or Vampire Lord to keep third-person animations and controls. Use the view key or zoom in. Turn the option off for the usual first-person view. The head camera follows the animated head after transformation. Replacer heads may place the eyes differently.

Ground melee attacks queue one follow-up. Extra taps do not stack. Hold attack during a swing to charge the next power attack after recovery. Releasing after the hold threshold keeps the request for up to 0.6 seconds. With grip switching enabled, hold Sheathe or use your assigned grip key. Select a grip during a swing to use it for the next queued melee attack. The current swing finishes in its original grip. With a sword, axe or mace in your right hand, your free hand reaches for the grip or lets go over 0.3 seconds on SE and AE. In a sprint it also does so with the weapon in your left hand. A grip change can pause the attack timer for up to 0.6 seconds.

**Female running animations** is on by default under **F1 > Vanilla Plus Controls > Animation packs > Order**. Turn it off and restart Skyrim to use the original female runs with less head movement. Walking and sprinting stay the same. Leave **Add behavior steps at load** enabled. The INI setting is `bFemaleRunReplacer=0` under `[AnimationPacks]`.

With two one-handed weapons drawn while swimming, hold both attack buttons to charge a dual power attack. Release to strike.

Smooth transitions lets two-handed light attacks follow through from either side in third person, even if a hit cuts the animation short. After a right swing, the next quick tap swings back from the left. Applies to the original greatsword, battleaxe and warhammer swings while standing, walking or running in any direction. Blocked attacks keep their recoil. VPC leaves Precision's wall recoil animations unchanged.

**Smooth light attack chains** skips an extra 60 ms arm fade between one-handed light attacks in third person. Use the original attack animations with a weapon in your right hand and your left hand empty. Stand still or move straight ahead. Attack timing and damage stay the same. The setting is on by default under **F1 > Attacks > Melee**. It requires **Smooth transitions**. To turn it off, set `bSmoothLightChains=0` under `[BlockingAndCombat]`.

With Smooth transitions on, arm movement carries into grip changes and attacks. Moving third-person swings adjust the planted foot. With built-in aim assist on, another enemy must stay the better target for 0.12 seconds to draw a swing away from a valid target. Steering overrides the delay.

In F1 under **Attacks > Attack turning**, disable **Turn during sneak attacks**. Leave **Move during sneak attacks** on to strafe. Target lock still works. You can also set `bSneakAttackSteering=0` under `[TDM]`. If you use True Directional Movement, its **Face Crosshair While Attacking** setting applies to standing and crouched attacks.

Enable Diagnostic logging under Advanced in F1 to see the last six grip and attack events.

To translate the F1 menu, edit `SKSE/Plugins/VanillaPlusControls_Translations.txt`. Translate the text after each tab, save as UTF-8 and restart Skyrim. Empty translations use English.

The optional NPC dodge setting reads matching roll and sidestep clips from supported OAR packs in The Ultimate Dodge Mod format. Restart after changing the setting.

Fast get-up under Movement > Getting up plays short get-up animations after a knockdown. You and NPCs have a setting each. Turn it off for the game's own animations. Restart after a change.

## Requirements

- [SKSE64](https://skse.silverlock.org/)
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)
- Optional: [SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352) for the F1 menu and the lock-on marker

## Compatibility

- Skyrim's Paraglider needs its own generated behaviors. You can attack in third person while jumping or falling. Press Activate on the way down to open the glider and cancel your attack. Close it and press Attack again to swing. If VPC doesn't recognize the jump states, it leaves them to Paraglider and skips its own third-person jump attacks.
- AE 1.6.1170: grip changes during combat and in a sprint, two-handed power attacks at takeoff, blocking on horseback and both camera views need in-game testing.
- SE 1.5.97, other 1.6.x versions and 1.7.x: not tested.
- Skyrim VR: built in, never run. Needs [VR Address Library for SKSEVR](https://www.nexusmods.com/skyrimspecialedition/mods/58101). Please report issues. Two-handed recovery, the female run setting, smooth light attack chains, blocking on horseback, grip switching, the horseback camera and the beast head camera are for SE and AE.

`VanillaPlusControls.log` lists every hook as installed or not installed at startup. Reports: set `bLogDiagnostics=1` and include the log and the game version.

## Build

Use Visual Studio with C++ desktop support, CMake 3.25 or newer and Ninja. Install spdlog, fmt, directxtk, directxmath and rapidcsv with vcpkg for x64-windows-static-md.

1. Clone [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) 16.7.0 with its OpenVR submodule into `extern/CommonLibSSE-NG`, or set `VPC_COMMONLIB_DIR`.
2. Set `VCPKG_ROOT` to the vcpkg checkout. Run in an x64 developer prompt:

```cmd
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static-md "-DRAPIDCSV_INCLUDE_DIRS=%VCPKG_ROOT%/installed/x64-windows-static-md/include"
cmake --build build --target VanillaPlusControls -j 4
```

## Credits

- [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) by alandtse and contributors
- [Classic Sprinting Redone](https://github.com/Vermunds/ClassicSprintingRedone-SE) by Vermunds: hold to sprint, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
- [Freeflow Combat](https://www.nexusmods.com/skyrimspecialedition/mods/204740) by Praisetheford for animation and timing reference
- [Combat Gameplay Overhaul](https://www.nexusmods.com/skyrimspecialedition/mods/33767) by DServant: reference for jump movement, leaning and grip timing
- Hook addresses: Open Animation Replacer and True Directional Movement by Ersh, Valhalla Combat and Shield of Stamina by dTry, PGPatcher by hakasapl, Sink Or Swim, Immersive Weapon Switch

## License

Copyright (C) 2026 Saruzoru. [GPL-3.0-or-later](LICENSE). Covers the source in this repository, not the game's files or separately installed assets.
