#!/usr/bin/env python3
"""Augment projects/ohos-physics-parkour/scenes/main.json for desktop gameplay.

Back-port of the OHOS physics_parkour gameplay data (reference/physics_parkour.ohos.json):
  1. Static colliders on all mesh geometry (OHOS: BuildStaticBoxColliders over static cubes).
  2. Workshop kinematic/dynamic bodies (crate/gate/lift/shuttles, OHOS CreateWorkshop specs).
  3. "Parkour Player" dynamic capsule entity at gameplay.playerSpawn.
  4. Main Camera third-person rig targeting the player.
  5. project.json "game" = "parkour".

Scene JSON quaternion convention is [w, x, y, z]; [1,0,0,0] is identity.
Run from the project directory:  python tools_augment_scene.py
"""
import json
import sys
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SCENE = ROOT / "scenes" / "main.json"
REF = ROOT / "reference" / "physics_parkour.ohos.json"
MANIFEST = ROOT / "project.json"
BACKUP = SCENE.with_suffix(".json.pre-gameplay.bak")

PLAYER_NAME = "Parkour Player"
PLAYER_VISUAL_NAME = "Parkour Player Body"
PLAYER_HEAD_NAME = "Parkour Player Head"

# Per-section palette for the 7 course segments (course side + accent).
SECTION_COLORS = [
    (0.16, 0.58, 0.52),  # 0 teal      (start)
    (0.20, 0.42, 0.72),  # 1 blue      (steps)
    (0.44, 0.33, 0.70),  # 2 indigo    (lateral)
    (0.70, 0.28, 0.52),  # 3 magenta   (beams)
    (0.78, 0.33, 0.22),  # 4 red       (shuttles)
    (0.82, 0.54, 0.18),  # 5 amber     (workshop approach)
    (0.26, 0.62, 0.28),  # 6 green     (finish)
]
EDGE_COLOR = (0.26, 0.29, 0.36)      # route edges / railings: dark slate
METAL_DARK = (0.38, 0.41, 0.47)      # guides / rails: steel

# entities that get an emissive white glow: (albedo, intensity)
EMISSIVE_GLOWS = {
    "Checkpoint beacon": ((0.55, 0.85, 1.0), 1.8),
    "Safe island beacon": ((1.0, 0.82, 0.35), 1.4),
    "Start return pad": ((0.4, 0.85, 0.95), 1.2),
    "Combined finish pad": ((1.0, 0.85, 0.4), 1.8),
    "Pressure plate": ((1.0, 0.35, 0.25), 1.0),
    "Plate edge light": ((1.0, 0.3, 0.2), 1.6),
}


def _base_material(albedo, metallic=0.0, roughness=0.55, emissive=None):
    mat = {
        "albedoPath": "", "normalPath": "", "roughnessPath": "",
        "metallicPath": "", "aoPath": "", "emissivePath": "",
        "albedoSamplerType": 2, "normalSamplerType": 2,
        "roughnessSamplerType": 2, "metallicSamplerType": 2,
        "aoSamplerType": 2, "emissiveSamplerType": 2,
        "albedoColor": list(albedo), "metallic": metallic,
        "roughness": roughness, "ao": 1.0, "emissiveIntensity": 0.0,
        "useAlbedoTexture": False, "useNormalTexture": False,
        "useRoughnessTexture": False, "useMetallicTexture": False,
        "useAOTexture": False, "useEmissiveTexture": False,
    }
    if emissive:
        # White emissive texture: albedo += white * intensity in model.frag,
        # giving an HDR bloom halo without authoring custom textures.
        path, intensity = emissive
        mat["emissivePath"] = path
        mat["useEmissiveTexture"] = True
        mat["emissiveIntensity"] = intensity
    return mat


def _jitter(albedo, name: str, amount: float = 0.08):
    """Deterministic per-block brightness variation so walls of same-color
    cubes do not read as one flat slab."""
    h = sum((i + 1) * ord(c) for i, c in enumerate(name)) % 97
    f = 1.0 + ((h / 96.0) - 0.5) * 2.0 * amount
    return tuple(min(1.0, c * f) for c in albedo)


def section_of(name: str) -> int:
    for token in name.split("_"):
        if token.isdigit() and int(token) < 7:
            return int(token)
    if "Checkpoint beacon" in name or "Safe island beacon" in name:
        digits = [c for c in name if c.isdigit()]
        if digits:
            return int(digits[0])
    return 0


def themed_material(name: str) -> dict:
    """Assign a cohesive color language to every mesh in the scene."""
    low = name.lower()

    # --- gameplay glow landmarks -------------------------------------------
    for key, (albedo, intensity) in EMISSIVE_GLOWS.items():
        if name.startswith(key):
            return _base_material(albedo, 0.0, 0.4,
                                  emissive=("engine/textures/white.png", intensity))

    # --- player --------------------------------------------------------------
    if "Parkour Player" in name:
        return _base_material((0.16, 0.55, 0.95), 0.0, 0.42)

    # --- workshop ------------------------------------------------------------
    if "Workshop" in name or "Gate overhead" in name:
        if "push crate" in low:
            return _base_material((0.52, 0.36, 0.20), 0.0, 0.8)   # wood crate
        if "sliding gate" in low:
            return _base_material((0.55, 0.60, 0.70), 0.75, 0.32) # brushed steel
        if "lift" in low:
            return _base_material((0.85, 0.62, 0.18), 0.6, 0.38)  # amber machine
        if "shuttle" in low:
            return _base_material((0.90, 0.42, 0.14), 0.55, 0.40) # hazard orange
        if "wall" in low:
            return _base_material(_jitter((0.30, 0.33, 0.40), name))
        if "lower floor" in low:
            return _base_material((0.22, 0.25, 0.31))
        if "upper landing" in low:
            return _base_material((0.44, 0.48, 0.55))
        if "route marking" in low:
            return _base_material((0.95, 0.80, 0.25), 0.0, 0.5)
    if name in ("Lateral shuttle", "Longitudinal shuttle"):
        return _base_material((0.90, 0.42, 0.14), 0.55, 0.40)
    if "guide" in low or "rail" in low or "railing" in low:
        return _base_material(METAL_DARK, 0.7, 0.35)

    # --- pool (fall hazard zone) ---------------------------------------------
    if "water" in low:
        return _base_material((0.05, 0.16, 0.34), 0.25, 0.12)
    if low.startswith("pool"):
        return _base_material(_jitter((0.12, 0.30, 0.34), name), 0.0, 0.5)

    # --- course geometry -------------------------------------------------------
    if "Route edge" in name:
        return _base_material(_jitter(EDGE_COLOR, name))
    if "Forward arrow" in name:
        sec = section_of(name)
        return _base_material(
            tuple(min(1.0, c * 1.9) for c in SECTION_COLORS[sec]), 0.0, 0.3)
    if name.startswith("Course_") or "rest island" in low \
            or "Pool approach" in low or "Pool entry" in low:
        sec = section_of(name)
        return _base_material(_jitter(SECTION_COLORS[sec], name))

    # --- start / finish structures ---------------------------------------------
    if "Start return" in name:
        return _base_material(_jitter(SECTION_COLORS[0], name, 0.05))
    if "Combined finish" in name:
        return _base_material(_jitter(SECTION_COLORS[6], name, 0.05))

    # --- everything else: neutral concrete --------------------------------------
    return _base_material(_jitter((0.58, 0.60, 0.64), name))

# OHOS CreateWorkshop: crate = dynamic box, mass 12, friction 0.55, no restitution,
# linear damping 0.4, LinearCast; gate/lift/shuttles = kinematic.
KINEMATIC_NAMES = {
    "Workshop sliding gate",
    "Workshop lift",
    "Lateral shuttle",
    "Longitudinal shuttle",
}
DYNAMIC_NAMES = {
    "Workshop push crate",
}


def rigid_body(kind: str) -> dict:
    if kind == "static":
        return {
            "type": 0, "shapeType": 0,
            "size": [1, 1, 1], "offset": [0, 0, 0],
            "mass": 0, "restitution": 0,
            "useGravity": False, "isTrigger": False,
            "useOBB": False, "syncWithModel": True, "autoFitToModel": True,
            "collisionModelPath": "", "collisionPrecision": 0.01,
            "useConvexHull": True, "maxConvexHullVertices": 256,
            "generatePerSubmesh": False,
        }
    if kind == "kinematic":
        return {
            "type": 2, "shapeType": 0,
            "size": [1, 1, 1], "offset": [0, 0, 0],
            "mass": 0, "restitution": 0,
            "useGravity": False, "isTrigger": False,
            "useOBB": False, "syncWithModel": True, "autoFitToModel": True,
            "collisionModelPath": "", "collisionPrecision": 0.01,
            "useConvexHull": True, "maxConvexHullVertices": 256,
            "generatePerSubmesh": False,
        }
    # dynamic crate: OHOS mass 12, friction handled by engine defaults.
    # Dynamics use syncWithModel=false (physics drives transform). Engine
    # convention: authored size is model-local (unit cube spans 2), then
    # scaled by transform.scale 0.6 -> world half extents 0.6 (matches OHOS
    # BoxShape(scale) and the cube.glb visual).
    return {
        "type": 1, "shapeType": 0,
        "size": [2, 2, 2], "offset": [0, 0, 0],
        "mass": 12, "restitution": 0,
        "useGravity": True, "isTrigger": False,
        "useOBB": False, "syncWithModel": False, "autoFitToModel": False,
        "collisionModelPath": "", "collisionPrecision": 0.01,
        "useConvexHull": True, "maxConvexHullVertices": 256,
        "generatePerSubmesh": False,
    }


def player_entity(next_id: int, spawn_feet: list) -> list:
    """Root physics entity (origin = feet, engine capsule convention) + visual child.

    Explicit capsule: engine CapsuleShape(size.y*0.5, size.x*0.5) => radius
    size.x/2 = 0.35, cylinder half-height size.y/2 = 0.59, total height 1.88
    (matches OHOS kPlayerCapsuleRadius/HalfHeight). offset [0, 0.94, 0] keeps
    the Transform origin at the feet; scale stays [1,1,1] so the shape is not
    wrapped in a ScaledShape.
    """
    root = {
        "id": next_id,
        "name": {"name": PLAYER_NAME},
        "transform": {
            "position": [spawn_feet[0], spawn_feet[1], spawn_feet[2]],
            "rotation": [1, 0, 0, 0],
            "scale": [1, 1, 1],
        },
        "hierarchy": {"parent": 4294967295, "children": [next_id + 1]},
        "rigidBody": {
            "type": 1, "shapeType": 2,
            "size": [0.7, 1.18, 0.7], "offset": [0, 0.94, 0],
            "mass": 70, "restitution": 0,
            "useGravity": True, "isTrigger": False,
            "useOBB": False, "syncWithModel": False, "autoFitToModel": False,
            "collisionModelPath": "", "collisionPrecision": 0.01,
            "useConvexHull": True, "maxConvexHullVertices": 256,
            "generatePerSubmesh": False,
        },
        "script": {"scriptName": ""},
    }
    def visual_piece(pid: int, name: str, y: float, scale: list) -> dict:
        return {
            "id": pid,
            "name": {"name": name},
            "transform": {"position": [0, y, 0], "rotation": [1, 0, 0, 0],
                          "scale": scale},
            "hierarchy": {"parent": next_id, "children": []},
            "mesh": {"type": 4, "modelPath": "engine/models/Base Model/cube.glb"},
            "render": {"visible": True, "castShadow": True, "receiveShadow": True,
                       "showAABB": False, "showOBB": False, "doubleSided": False,
                       "wireframe": False},
            "material": themed_material(name),
            "script": {"scriptName": ""},
        }

    # Two-piece avatar: torso (0.10..1.26) + head (1.26..1.88), inside the
    # 1.88 capsule so the collider stays authoritative.
    body = visual_piece(next_id + 1, PLAYER_VISUAL_NAME, 0.68, [0.56, 0.58, 0.50])
    head = visual_piece(next_id + 2, PLAYER_HEAD_NAME, 1.57, [0.40, 0.31, 0.40])
    head["material"] = _base_material((0.85, 0.90, 0.96), 0.0, 0.5)
    root["hierarchy"]["children"] = [next_id + 1, next_id + 2]
    return [root, body, head]


def third_person_camera(cam: dict) -> None:
    camera = cam.setdefault("camera", {})
    camera["thirdPersonEnabled"] = True
    camera["thirdPersonTargetName"] = PLAYER_NAME
    camera["thirdPersonTargetOffset"] = [0, 0.95, 0]
    camera["thirdPersonDistance"] = 6.0
    camera["thirdPersonMinDistance"] = 2.0
    camera["thirdPersonMaxDistance"] = 14.0
    camera["thirdPersonYaw"] = 180.0
    camera["thirdPersonPitch"] = 12.0
    camera["thirdPersonCaptureMouse"] = True  # FPS-style look without holding RMB
    camera["thirdPersonAimEnabled"] = False


def main() -> int:
    if not SCENE.exists():
        print(f"scene missing: {SCENE}", file=sys.stderr)
        return 1
    if BACKUP.exists():
        # Idempotent: always augment the pristine backup, never a previously
        # augmented scene (rigidBody blocks and the player are re-injected).
        shutil.copy2(BACKUP, SCENE)
    else:
        shutil.copy2(SCENE, BACKUP)
        print(f"backup: {BACKUP.name}")

    scene = json.loads(SCENE.read_text(encoding="utf-8"))
    ref = json.loads(REF.read_text(encoding="utf-8"))
    gameplay = ref.get("gameplay", {})
    spawn = gameplay.get("playerSpawn", [0, 6.98, 0])

    ents = scene["entities"]
    stats = {"static": 0, "kinematic": 0, "dynamic": 0, "skipped": 0}
    for e in ents:
        name = e.get("name", {}).get("name", "")
        if "mesh" not in e:
            stats["skipped"] += 1
            continue
        if name in DYNAMIC_NAMES:
            e["rigidBody"] = rigid_body("dynamic")
            stats["dynamic"] += 1
        elif name in KINEMATIC_NAMES:
            e["rigidBody"] = rigid_body("kinematic")
            stats["kinematic"] += 1
        else:
            e["rigidBody"] = rigid_body("static")
            stats["static"] += 1
        # Visual polish: cohesive per-section palette + emissive landmarks.
        e["material"] = themed_material(name)

    names = {e.get("name", {}).get("name") for e in ents}
    if PLAYER_NAME not in names:
        next_id = max(e.get("id", 0) for e in ents) + 1
        ents.extend(player_entity(next_id, spawn))
        stats["player"] = next_id

    for e in ents:
        if e.get("name", {}).get("name") == "Main Camera":
            third_person_camera(e)
            # 无头/非第三人称路径的相机基准:置于出生点后方,正对跑道 -z 方向
            # (第三人称系统在运行时会用 yaw/pitch 接管,不依赖此 transform)
            e["transform"]["position"] = [0.0, 9.2, 5.0]
            e["transform"]["rotation"] = [1, 0, 0, 0]
            stats["camera"] = True

    # 编辑器/无头相机:置于出生点后方,正对跑道 -z 方向(玩家相机相对移动的基准)
    scene["editorCamera"]["position"] = [0.0, 9.2, 5.0]
    scene["editorCamera"]["yaw"] = -104.4
    scene["editorCamera"]["pitch"] = -8.0
    # 主灯稍亮一点,让分段配色读得出来
    for e in ents:
        if e.get("name", {}).get("name") == "Directional Light":
            e["light"]["intensity"] = 1.6
            e["light"]["color"] = [1.0, 0.97, 0.92]

    SCENE.write_text(json.dumps(scene, ensure_ascii=False, indent=2),
                     encoding="utf-8")

    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    manifest["game"] = "parkour"
    MANIFEST.write_text(json.dumps(manifest, ensure_ascii=False, indent=2),
                        encoding="utf-8")

    print("entities:", len(ents), stats)
    print("gameplay source: fallY/checkpoints/workshop/portals embedded in games/parkour")
    print("manifest game =", manifest["game"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
