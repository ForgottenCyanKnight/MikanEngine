#pragma once
// Portable original prototype rules. Engine systems own entities, animation,
// physics, rendering and audio; these rules never create another native runtime.
#include "source/progression.h"
#include "source/inventory.h"
#include "source/arena_waves.h"
#include "source/parkour_course.h"
#include "source/weapon_state.h"
#include "source/save_store.h"
#include "source/camera_collision.h"
#include "source/pose_transition.h"
#include "source/gameplay_lights.h"
#include "source/enemy_activity.h"

namespace ohos_port {
inline constexpr float PlayerMaxHealth=100,EnemyMaxHealth=100;
inline constexpr int InitialGold=100,EnemyKillGold=25,EnemyKillXp=50;
inline constexpr float WalkSpeed=1.3f,SprintSpeed=2.6f,TurnSpeed=12;
inline constexpr float AttackDamage=25,EnemyDamage=8;
inline constexpr float UnarmedReach=1.75f,SwordReach=2.4f,EnemyReach=1.45f;
inline constexpr float MinimumAttackCooldown=.75f,AttackInvulnerability=.20f;
inline constexpr float HitInvulnerability=.45f,HitLock=.333f,HitFlash=.18f;
inline constexpr float ArenaEnemySpeed=1.15f,ArenaEnemyCooldown=1.15f;
inline constexpr float CapsuleRadius=.35f,CapsuleHalfHeight=.59f,CharacterPadding=.02f;
inline constexpr float VisualOriginOffset=CapsuleHalfHeight+CapsuleRadius+CharacterPadding;
inline constexpr float DefaultCameraDistance=2.8f,ParkourCameraDistance=4.2f;
inline constexpr float LookSensitivity=.0055f,PitchLimit=1.35f,MinimumCameraDistance=1.2f,MaximumCameraDistance=6;
struct Vec3{float x=0,y=0,z=0;};
struct Checkpoint{Vec3 spawn,halfExtents;};
struct ParkourCourse{bool enabled=false;float fallY=0;int revision=1,completionReward=0;std::vector<Checkpoint> checkpoints;};
struct ShopEntry{const char* name;int price;int itemDef;int ammo;};
// Original shop order: potion, ammo, helmet, leather armor, robe.
inline constexpr ShopEntry Shop[5]={{"药水",50,4,0},{"弹药",40,-1,12},{"铁盔",120,1,0},{"皮甲",150,2,0},{"法袍",200,3,0}};
inline bool Buy(int index,int& gold,inventory::State& inventory,gameplay::PistolState& pistol){
 if(index<0||index>=5)return false;const auto& item=Shop[index];
 if(gold<item.price)return false;
 if(item.ammo)pistol.reserve+=item.ammo;
 else if(!inventory.AddItem(item.itemDef))return false;
 gold-=item.price;return true;
}
} // namespace ohos_port
