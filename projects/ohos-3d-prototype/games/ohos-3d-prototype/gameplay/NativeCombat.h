#pragma once
// Adapted from MikanEngine-ohos gameplay/arena_combat.inl and native combat
// rules at 26b899c040728b3ef3fc5af492f3d0b8d270b707. See source-lock.json
// and source/LICENSE.upstream.txt. Physics/render/audio remain host-owned.
#include "SourceGameplay.h"
#include "SourceActions.h"
#include <array>
#include <functional>
#include <vector>

namespace ohos_port {
// World positions refer to the source normalized character's render center.
// Trace returns a first solid hit fraction [0,1]; 1 means unobstructed. The
// host excludes player/enemy character bodies and sensors from this world test.
using SolidTrace=std::function<float(const Vec3& from,const Vec3& to)>;
enum class CombatEventKind {PlayerMelee,Shot,EnemyHit,EnemyDied,EnemyRemoved,EnemyAttack,PlayerHit,PlayerDied,WaveStarted,ArenaComplete};
struct CombatEvent {CombatEventKind kind;int enemy=-1;int value=0;};
struct EnemyState {
 Vec3 center{},homeCenter{},desiredVelocity{};float yaw=0,health=100;
 float attackCooldown=0,hitInvulnerability=0,hitLock=0,attackAge=10,deathAge=0,dissolve=0;
 const char* clip="Idle_Loop";unsigned clipRevision=0;float clipTime=0,transition=.18f;bool clipLoop=true;
 bool alive=false,visible=false,returningHome=false;
};
struct SpawnRequest {int index;Vec3 center;};
struct CombatInput {
 bool attackPressed=false,reloadPressed=false,swimming=false;
 bool moving=false,sprinting=false,grounded=true,jumpPressed=false,crouching=false;
 Vec3 playerCenter{},cameraEye{},rayDirection{0,0,-1},muzzle{};
 float playerYaw=0;bool muzzleValid=false;
 std::array<Vec3,4> enemyCenters{};
 unsigned enemyCentersMask=0; // Physics supplies only entries with a live body.
};
class NativeCombat {
public:
 NativeCombat(){spawnRequests.reserve(4);events.reserve(32);}
 inventory::State inventory;
 gameplay::PistolState pistol;
 gameplay::SwordState sword;
 gameplay::ArenaWaves waves;
 std::array<EnemyState,4> enemies{};
 std::vector<SpawnRequest> spawnRequests;
 std::vector<CombatEvent> events;
 float health=100,attackCooldown=0,attackInvulnerability=0,hitInvulnerability=0,hitLock=0,hitFlash=0;
 float attackClipDuration=.87f,enemyAttackClipDuration=.8666667f,enemyDeathClipDuration=1.35f;
 int gold=100;
 bool arena=false,attackAccepted=false;
 SourcePlayerActions playerActions;
 float playerTransition=.18f;
 const char* playerClip="Idle_Loop";unsigned playerClipRevision=0;float playerClipTime=0;bool playerClipLoop=true;
 // Retains wallet/inventory/progression, resets health, ammo and encounter.
 // Arena needs four source gate centers; non-arena can enable one target.
 void ResetEncounter(bool arenaMode,const std::vector<Vec3>& gates={},bool singleEnemy=false,Vec3 enemyCenter={12,0,-12});
 void Tick(float dt,const CombatInput& input,const SolidTrace& trace={});
 int AliveCount()const;
 int VisibleCount()const;
 int ActiveWeapon()const{return pistol.equipped?0:(sword.drawn?5:inventory::kNoItem);}
 bool PlayerDead()const{return health<=0;}
 bool PlayerCanMove()const{return health>0&&hitLock<=0;}
private:
 std::array<Vec3,4> gates_{{{0,.02f,-8.2f},{8.2f,.02f,0},{0,.02f,8.2f},{-8.2f,.02f,0}}};
 void SpawnWave(int count);
 void HitEnemy(int index,float damage);
 void UpdateClips(float dt,const CombatInput& input);
};
} // namespace ohos_port

#include "NativeCombat.inl"
