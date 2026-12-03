# Original prototype behavior audit

Reference revision: `26b899c040728b3ef3fc5af492f3d0b8d270b707` of
`ForgottenCyanKnight/MikanEngine-ohos`. Paths below are relative to
`ohos-project/entry/src/main/cpp/application/`. Updated 2026-12-02 after the
native host integration. The right column records the current implementation
mapping, rather than a remaining-work list. Source renderer/platform loops are
not embedded as another runtime; their behavior and shader equations use native
MikanEngine scene, animation, physics, UI and postprocess interfaces.

Implementation mapping and validation are separate: the end-to-end scenario
below exercises a bounded workflow, not every source branch or every Android
device. This audit does not claim 100 percent pixel or frame identity.

| Area | Actual source behavior and location | Current host mapping |
| --- | --- | --- |
| Main menu | `vulkan_sdl.cpp:5927`: Chinese title/subtitle, Start opens save selection, Settings opens menu settings. Background orbits at `.12 rad/s` (`7662`). | `PrototypeHud` uses the source title/menu coordinates and Chinese SDF labels. `ChangeScreen`/`UpdateCamera` keep menu camera updates and the source sky-only scene mode. Start-to-save selection passes the native Canvas scenario. |
| Save selection | `gameplay/save_session.inl:89`: three records/page, next/previous, create, delete mode, explicit deletion confirmation, cancel, dated slot titles. | `SourceSession` and `save_ui::Draw/Layout` are wired to live records, three-row pagination, deletion mode/confirmation and dates. Native Canvas checks cover opening the list and creating a slot; the scenario does not exercise every deletion branch. |
| New game | `save_session.inl:115`: create and persist a fresh record before loading. Source `Record` defaults apply: gold **0**, health100, source starter inventory, 12/24 ammo, no weapon drawn; hub center `(0,.02,3)`. | `SourceSession::NewGame` persists the fresh record before `BeginLoad`/`ApplyRecord`. The final native scenario checks gold0, health100, starter ammunition, active slot and grounded spawn. |
| Save/update | `save_session.inl:35`: current active slot overwritten, not a new slot every button tap. Save at the authored save-point coordinates, grounded, horizontal distance≤1.5, elevation difference<.45, live player. | `NearSavePoint`, `CaptureSavePoint` and `SourceSession::SaveCurrent` are called by the contextual save action. Native Canvas validation checks active-slot overwrite and the authored save coordinate; no active ID exposes no save action. |
| Saved state | `save_session.inl:40`: position/yaw/HP, wallet, complete inventory/growth, ammunition, weapon choice, parkour progress/reward/version, latched gate, opened chest, killed training enemy. | `PrototypeGame::Save`/`ApplyRecord` map the record fields, including growth, ammo, weapon, course, gate, chest and training-enemy state. The Store whitelist remains. The native scenario verifies the active slot and selected state; exhaustive round trips are not asserted. |
| Retry | `vulkan_sdl.cpp:5456`: load the active saved record when it exists; otherwise reset gameplay. | The Retry action uses `SourceSession::Current` and `BeginLoad` when an active slot exists; otherwise it resets gameplay. This is integrated, but not a separate assertion in the final Canvas workflow. |
| Course revisions | `save_session.inl:62`: stale course version resets progress and returns to the current authored start; gate stays closed. Completed older saves count the reward as claimed. | `RestoreCourse` is used while restoring a record; revised routes reset progress and use the current authored spawn with a closed gate. Source rules tests cover helper behavior; a migration fixture is not part of the final workflow. |
| Scene travel | `vulkan_sdl.cpp:983`: source scene reset wrapped by snapshots/restoration of pistol, sword and health. Wallet/inventory persist. Portal cooldown2.5s. | `EnterArea` preserves wallet/inventory, health and weapon state and applies the source portal cooldown. The native scenario checks that travel to the arena retains equipment and ammunition. |
| Portal triggers | `vulkan_sdl.cpp:941`: circular horizontal radius and vertical difference≤1.5; nearest portal label shown within8m. | The `SourceActions.h` circular/vertical source trigger and nearest-label helpers are used by `CheckPortals`. The source trigger geometry is retained; the final scenario uses controlled area travel rather than walking every portal. |
| Settings | `vulkan_sdl.cpp:5561,8611`: debug FPS off; sensitivity `.5/1/2` default1; bloom on; scene scale `1/.75/.5/.25` default1; UI opacity `1/.8/.6/.4/.2` default.8; shadows off/1024/2048/4096 default2048; glass on; FXAA on; wireframe off. Scrollable panel. | `SourceSettings`, original `settings_ui` and `ApplySettings` are connected. Native Canvas checks exercise scrolling, real bloom/FXAA changes, opacity cycling/restoration and pause/resume; other switches remain integrated but not all are end-to-end assertions. |
| HTML experiment | `vulkan_sdl.cpp:5575`: opens the OHOS native route `mikan://html-game`; bundled web examples live in rawfile/html. | The original settings action opens `assets/html/index.html` through `Platform::OpenBundledWebPage`; all 14 bundled files and Android system-WebView routing are included. Android WebView presentation/lifecycle still needs device validation. |
| Movement | `vulkan_sdl.cpp:7683`: .15 stick deadzone, magnitude-scaled speed1.3/2.6; sprint disabled during crouch; turn12rad/s; locked movement/jump while hit. `touch_controller.cpp` toggles sprint and crouch; two camera fingers pinch without also rotating. | Original touch roles feed the public native character motor; sprint and crouch are toggles, movement uses source deadzone/speed, and two camera fingers derive pinch without look. Native UI probes verify move/look/action separation; exhaustive movement parity is not claimed. |
| Character motor | `physics/jolt_gameplay_physics.cpp:558`: capsule .35/.59 with .02 padding, jump5, gravity−9.81, acceleration18/deceleration26/air2.5, retain momentum when released airborne, moving ground support, steps. | Public `CharacterMotor3D` carries source capsule, movement and support parameters in the shared Jolt world. Character-motor CTest passes; the final native scenario checks grounded spawn and stable course respawn. |
| Swimming | `water/water_surface.h:43`: enter when water depth above feet≥.85, exit at<.65; bounded water plane, floating feet at height−.95, collision-safe shoreline step. | `SourceActions` water-state rules and `UpdateSwimming` are wired before motor movement, including source loops and combat/weapon suppression. The final scenario loads the water course but does not swim its complete route. |
| Body actions | `vulkan_sdl.cpp:6984`: hit/death priority, source attack cadence and clip duration, jump start .35→loop .5→land .45, locomotion/crouch/swim loops. Different local-TRS transition durations per action. | `NativeCombat::playerActions`, clip/loop selection and transition values feed the native animator. Source combat rules and animation infrastructure have focused tests; the final scenario does not enumerate every action transition. |
| Weapon layers | `weapon_gameplay.h:75`, `vulkan_sdl.cpp:7144`: upper-body subtree rooted at DEF-spine.001; sword idle only outside attack/jump/hit/swim/death; pistol shoot pose .30s, reload by clip duration, idle/aim sampled at0. Continuous neutral→up/down aim by `min(1,abs(pitch))`, matching quaternion hemispheres. | `SourceWeaponPose` drives the native primary/secondary local-TRS blend, upper-body mask and source transition. Pistol draw and one-shot ammunition behavior pass native Canvas checks; every pitch/reload visual pose is not screenshot-matched. |
| Follow camera | `vulkan_sdl.cpp:7771`: 8/s delayed follow focus; aim shift .55 sideways and .25up, same requested orbit distance; death focus falls toward center−.4 at5/s. Sphere sweep protects both focus shift and camera eye; near-plane radius respects aspect. | `SourceFollowCamera` uses the native solid-sphere query. Final native checks verify that falling resets source follow focus and that the respawn stays grounded and stable. |
| Melee/ranged | `gameplay/arena_combat.inl`: ranges1.75/2.4, wall LOS, capsule ray gun targeting, barrel LOS, ammo12/24, reload1.6667, gun cooldown.35, active-gear stats, hit locks/iframes. | `NativeCombat` is wired to real motor/LOS queries and source audio/visual events. Final native Canvas checks verify one shot per press, ammunition decrement and no repeated shot after release; full weapon combat balance is not a final-scenario assertion. |
| Enemies/waves | `arena_combat.inl`, `arena_waves.h`: arena waves1..4, gates rotate, wait3s only after both alive and visible counts are0, speed1.15, attack cadence1.15; kill25gold/50XP. Legacy training enemy speed.55 and detection/home leash. | `NativeCombat` drives the source wave rules; the host owns native capsules and removes dead collision bodies. Final native checks cover source countdown and the first live physical actor, not clearing all four waves. |
| Death/dissolve | `vulkan_sdl.cpp:7354`: hold death pose for max(2.2,clip+.85), then1.2s world-space smooth-noise dissolve with emissive ember edge. Player death clip holds final pose then retry menu. | `enemy.dissolve` reaches the public per-instance material effect, depth and shadow paths, while player death leads to the source retry screen. Model-visual-effects CTest passes; full death imagery remains a visual/device acceptance item. |
| Chest | `vulkan_sdl.cpp:5416`: case-sensitive Chest model lookup, horizontal2.2m prompt, opens once for100gold. Save prompt takes priority. Open state persists through scene resets and is restored from a save. **No model opening animation is actually referenced.** Current rawfile authored scenes contain no Chest path, so this may be a dormant demo facility. | Source chest lookup, interaction and saved state are wired; save retains prompt priority. No chest model or opening animation was invented. Current authored scenes have no matching Chest path, so this remains a dormant source branch rather than a demonstrated reachable mechanic. |
| Workshop/parkour | `physics/jolt_gameplay_physics.cpp:227`: .6s pressure plate latch, 1.8m/s gate rise to3.8m, moving platform waits/triangular paths, delayed oscillating lift, crate reset on fall; seven ordered checkpoints; completion reward gives both gold and XP once. | Native workshop/course helpers and exact `SourceWorkshopGuide` instructions are wired. Final native checks load the seven-checkpoint course and exercise real fall/respawn/follow reset; the entire crate/gate/lift/swim/completion route is not automated. |
| Minimap | `minimap_hud.h`: 128×128 CPU terrain cache, local48m map rendered16×16 elevation raster, static rotated footprints, player heading, clipped markers and healing/activity rings. | `PrototypeMinimap` builds the 128x128 source terrain cache and actual static/moving footprints; `minimap_ui` retains the original 48m/16x16 rendering. Source geometry is integrated; terrain colors have not been pixel-diffed against an Android reference. |
| Helmet demo | `helmet_display.h`, `vulkan_sdl.cpp:6257`: four spinning helmets atx−8,z4/1/−2/−5 with albedo/world-normal/metal-rough-AO/full-PBR modes and proximity labels. | `PrototypeGeneratedScene` creates the four source helmets and proximity labels. Public ALBEDO/WORLD NORMAL/MRA/PBR modes preserve imported textures. Material effect contracts have focused tests; four-device screenshot equality is not asserted. |
| HUD/feedback | `vulkan_sdl.cpp:5816,5992`: projected enemy HP, hit red flash, transient messages3.5s, shot expanding reticle and hit×, ammo/reload feedback, course/wave progress, nearest portal and contextual save/chest prompt. | `PrototypeHud` receives live source states and enemy head projections. Its 713 authored CustomWidget nodes retain source geometry, SDF labels and glass controls. Three-aspect UI probes and the final 21-click/2-scroll Canvas workflow pass; pixel/frame identity is not claimed. |
| Gunfire | `shaders/scene_water.frag:103`: exactly seven world-space particles, main flash≤.055s, burst≤.18s, HDR orange radiance, occluded by opaque depth. **No source tracer line exists.** | `PrototypeGeneratedScene::PistolShot` supplies the mounted muzzle data to the adapted source shader, which retains seven depth-tested HDR particles. No tracer was added. The native scenario verifies shot input/ammunition; visual particle matching needs separate review. |
| Portal/save visuals | `scene_water.frag:142`: luminous animated portal rectangles with edge/ripple pattern, save-point four-sided .65m half-width curtain rising1.55m with blue fade. | Source `scene_water.frag` equations run as project postprocess shaders with authored per-area portal/checkpoint data and native depth. The saving action is validated; ripple/curtain images are not covered by the gameplay assertions. |
| Audio | `app_main.cpp:159`: loads hit/pistol only. Source shot gain.65, enemy-hit.55, non-arena player hit.70/death.95, arena hit.70. Application pauses/resumes audio around background lifecycle. No automatic music.mp3 call exists in this native prototype. | The host loads source hit/pistol sounds and consumes source events with their gains through the engine audio lifecycle. No automatic BGM was added. Android background/resume audio behavior is not yet device-tested. |

The full source includes legacy scene JSONs not all linked from the current
hub. Their authored data remains imported/loadable in this port; dormant source
facilities are distinguished from mechanics used by the reachable scenes.

## Integration and verification snapshot — 2026-12-03

Repackaged on 2026-12-03 with the retained helmet attribution; gameplay and UI code are unchanged.
The cloud baseline APK is 74,921,618 bytes (71.45 MiB), SHA-256
`8a6945f3ca4cff42d6ae67a7f559227c6018f48a1993e663efc404569370dbdd`.
Release/CI rebuilds use their own signing identity and encryption salt; their accompanying
SHA256SUMS, rather than the baseline hash, identifies those artifacts.
Android package construction and static integrity checks do not establish device
rendering, touch behavior, thermal performance or background-resume correctness.
Android device acceptance is still outstanding.

The final native scenario `original-prototype-end-to-end` reports `passed=true`
with all 59 checks passing. It uses 21 actual Canvas clicks and 2 scrolling drags,
records zero fallback activations, and exits cleanly with code 0. It covers menu
and save creation, original fresh defaults, inventory/equipment, growth page
navigation, single-shot behavior, authored-point save overwrite, selected real
settings, pause/resume, arena travel/countdown/first actor and course fall/respawn.
It does not automate complete four-wave victory or the full seven-checkpoint
route. Cloud evidence: `/workspace/ohos-validation/result-final.json`.

A separate real editor-host smoke run uses `editor=on`, loads `libEditor.so` and
the project, renders 14 frames and shuts down cleanly. Frame 12 is captured at
1920x1040 with `scene-and-game-ready` metadata. Cloud evidence:
`/workspace/ohos-editor-final.log` and `/workspace/ohos-editor-final.json`.
This confirms loading/rendering in the editor host; it does not certify every
editor interaction or save/reopen workflow.

Six native infrastructure CTests pass (character motor, pose crossfade, model
visual effects, model-animation crossfade, glTF skin import and mobile shader
contract). Separate UI probes cover 1280x720, 2412x1084 and 720x1280 source geometry,
independent fingers, cancellation, scrolling, control targets and clamped loading
progress. Source IBL faces/mips and the original BRDF rows pass byte-exact GPU
readback checks, and the related shaders validate for Vulkan 1.0.

The original source itself has distinct Vulkan/GLES loading pages and glass
capture boundaries. This port uses Vulkan loading geometry and the engine's
final-LDR backdrop capture. CSM filtering and platform floating-point behavior
remain material comparison limits; implementation/source-parameter matching is
not a claim of 100 percent cross-backend pixel or frame identity.
