#include <cmath>

namespace ohos_port {
namespace combat_detail {
inline Vec3 Add(Vec3 a,Vec3 b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline Vec3 Sub(Vec3 a,Vec3 b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
inline Vec3 Scale(Vec3 a,float s){return {a.x*s,a.y*s,a.z*s};}
inline float Length(Vec3 a){return std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z);}
inline float ClearDistance(const SolidTrace& trace,Vec3 from,Vec3 to){
 const float distance=Length(Sub(to,from));if(!trace)return distance;
 const float fraction=trace(from,to);return std::isfinite(fraction)?distance*std::clamp(fraction,0.f,1.f):0;
}
}
inline void NativeCombat::ResetEncounter(bool arenaMode,const std::vector<Vec3>& gates,bool singleEnemy,Vec3 enemyCenter){
 arena=arenaMode;waves={};enemies={};spawnRequests.clear();events.clear();
 health=PlayerMaxHealth;attackCooldown=attackInvulnerability=hitInvulnerability=hitLock=hitFlash=0;attackAccepted=false;
 pistol.Reset();sword.Holster();
 playerActions.Reset();playerClip="Idle_Loop";playerClipRevision=playerActions.revision;playerClipTime=0;playerClipLoop=true;playerTransition=.18f;
 if(gates.size()>=4)for(int i=0;i<4;++i)gates_[i]=gates[i];
 if(!arena&&singleEnemy){auto& enemy=enemies[0];enemy.center=enemy.homeCenter=enemyCenter;enemy.alive=enemy.visible=true;spawnRequests.push_back({0,enemyCenter});}
}
inline int NativeCombat::AliveCount()const{int n=0;for(const auto& enemy:enemies)n+=enemy.alive;return n;}
inline int NativeCombat::VisibleCount()const{int n=0;for(const auto& enemy:enemies)n+=enemy.visible;return n;}
inline void NativeCombat::SpawnWave(int count){
 for(int i=0;i<count&&i<4;++i){enemies[i]={};auto& enemy=enemies[i];enemy.center=enemy.homeCenter=gates_[(i+count-1)%4];
  enemy.alive=enemy.visible=true;enemy.health=EnemyMaxHealth;enemy.attackCooldown=.7f+i*.2f;spawnRequests.push_back({i,enemy.center});}
 events.push_back({CombatEventKind::WaveStarted,-1,count});
}
inline void NativeCombat::HitEnemy(int index,float damage){
 auto& enemy=enemies[index];enemy.health=std::max(0.f,enemy.health-damage);enemy.hitInvulnerability=HitInvulnerability;enemy.hitLock=HitLock;
 events.push_back({CombatEventKind::EnemyHit,index});
 if(enemy.health<=0){enemy.alive=false;enemy.visible=true;enemy.desiredVelocity={};enemy.deathAge=enemy.dissolve=0;
  gold+=EnemyKillGold;inventory.growth.Gain(EnemyKillXp);events.push_back({CombatEventKind::EnemyDied,index,EnemyKillGold});}
}
inline void NativeCombat::Tick(float dt,const CombatInput& input,const SolidTrace& trace){
 events.clear();spawnRequests.clear();attackAccepted=false;
 if(!std::isfinite(dt)||dt<=0)return;
 dt=std::min(dt,.1f);
 const auto tick=[dt](float& timer){timer=std::max(0.f,timer-dt);};
 tick(attackCooldown);tick(attackInvulnerability);tick(hitInvulnerability);tick(hitLock);tick(hitFlash);
 for(int i=0;i<4;++i){auto& enemy=enemies[i];enemy.desiredVelocity={};
  if(enemy.alive&&(input.enemyCentersMask&(1u<<i)))enemy.center=input.enemyCenters[i];
  tick(enemy.attackCooldown);tick(enemy.hitInvulnerability);tick(enemy.hitLock);enemy.attackAge+=dt;
  if(enemy.visible&&!enemy.alive){enemy.deathAge+=dt;
   const float hold=std::max(2.2f,enemyDeathClipDuration+.85f);
   enemy.dissolve=std::clamp((enemy.deathAge-hold)/1.2f,0.f,1.f);
   if(enemy.deathAge>=hold+1.2f){enemy.visible=false;events.push_back({CombatEventKind::EnemyRemoved,i});}}
 }
 if(health<=0){pistol.pendingFire=pistol.pendingReload=pistol.fired=pistol.hit=false;UpdateClips(dt,input);return;}
 const bool allowed=!input.swimming&&hitLock<=0;
 if(allowed&&!pistol.equipped&&input.attackPressed&&attackCooldown<=0){
  attackAccepted=true;attackCooldown=std::max(MinimumAttackCooldown,attackClipDuration);attackInvulnerability=AttackInvulnerability;
  events.push_back({CombatEventKind::PlayerMelee});}
 if(pistol.equipped&&input.attackPressed)pistol.pendingFire=true;
 if(input.reloadPressed)pistol.pendingReload=true;
 pistol.Tick(dt,allowed);
 int shot=-1;float closest=60;
 if(pistol.fired){events.push_back({CombatEventKind::Shot});Vec3 direction=input.rayDirection;const float length=combat_detail::Length(direction);
  if(length>.0001f&&std::isfinite(length)){direction=combat_detail::Scale(direction,1/length);
   closest=combat_detail::ClearDistance(trace,input.cameraEye,combat_detail::Add(input.cameraEye,combat_detail::Scale(direction,60)));
   for(int i=0;i<4;++i)if(enemies[i].alive){const auto& e=enemies[i];const float hit=gameplay::RayEnemy(input.cameraEye.x,input.cameraEye.y,input.cameraEye.z,direction.x,direction.y,direction.z,e.center.x,e.center.y,e.center.z);
    if(hit<closest){closest=hit;shot=i;}}
   if(shot>=0&&input.muzzleValid){const auto target=combat_detail::Add(input.cameraEye,combat_detail::Scale(direction,closest));const float distance=combat_detail::Length(combat_detail::Sub(target,input.muzzle));
    if(distance>.001f&&combat_detail::ClearDistance(trace,input.muzzle,target)<distance-.01f)shot=-1;}
  }
  pistol.hit=shot>=0;if(pistol.hit)pistol.hitFlash=.18f;
 }
 for(int i=0;i<4;++i){auto& enemy=enemies[i];if(!enemy.alive)continue;
  float dx=input.playerCenter.x-enemy.center.x,dz=input.playerCenter.z-enemy.center.z,distance=std::sqrt(dx*dx+dz*dz);
  bool melee=attackAccepted&&distance<=(sword.drawn?SwordReach:UnarmedReach)&&std::abs(input.playerCenter.y-enemy.center.y)<=1.5f&&enemy.hitInvulnerability<=0;
  if(melee&&distance>.01f)melee=combat_detail::ClearDistance(trace,input.playerCenter,{enemy.center.x,input.playerCenter.y,enemy.center.z})>=distance-.01f;
  if(melee||shot==i)HitEnemy(i,AttackDamage*inventory.Stats(shot==i?0:(sword.drawn?5:inventory::kNoItem)).attack);
  if(!enemy.alive||enemy.hitLock>0)continue;
  bool chase=true;
  if(!arena){
   const float hx=enemy.center.x-enemy.homeCenter.x,hz=enemy.center.z-enemy.homeCenter.z,home=std::sqrt(hx*hx+hz*hz);
   const float px=input.playerCenter.x-enemy.homeCenter.x,pz=input.playerCenter.z-enemy.homeCenter.z;
   const bool inside=px*px+pz*pz<=gameplay::kEnemyActivityRadius*gameplay::kEnemyActivityRadius;
   if(home>gameplay::kEnemyActivityRadius||!inside||distance>gameplay::kEnemyDetectionRadius)enemy.returningHome=true;
   if(home<=.25f)enemy.returningHome=false;
   chase=!enemy.returningHome&&inside&&distance<=gameplay::kEnemyDetectionRadius;
   if(!chase){dx=-hx;dz=-hz;distance=home;}
  }
  if(distance>.001f)enemy.yaw=std::atan2(dx,dz);
  if(distance>(chase?EnemyReach:.25f)){const float speed=arena?ArenaEnemySpeed:.55f;enemy.desiredVelocity={dx/distance*speed,0,dz/distance*speed};}
  else if(chase&&enemy.attackCooldown<=0){enemy.attackCooldown=ArenaEnemyCooldown;enemy.attackAge=0;events.push_back({CombatEventKind::EnemyAttack,i});
   if(attackInvulnerability<=0&&hitInvulnerability<=0){health=std::max(0.f,health-EnemyDamage/inventory.Stats(ActiveWeapon()).defense);
    hitInvulnerability=HitInvulnerability;hitLock=HitLock;hitFlash=HitFlash;events.push_back({CombatEventKind::PlayerHit,i});
    if(health<=0){pistol.aiming=false;hitLock=0;for(auto& e:enemies)e.desiredVelocity={};events.push_back({CombatEventKind::PlayerDied,i});break;}}}
 }
 if(arena&&health>0){const bool wasComplete=waves.complete;const int count=waves.Update(dt,AliveCount(),VisibleCount());if(count)SpawnWave(count);
  if(waves.complete&&!wasComplete)events.push_back({CombatEventKind::ArenaComplete});}
 UpdateClips(dt,input);
}
inline void NativeCombat::UpdateClips(float dt,const CombatInput& input){
 const auto choose=[](const char*& current,unsigned& revision,float& time,bool& loop,const char* next,bool repeats,bool restart=false){
  if(restart||std::strcmp(current,next)!=0){current=next;++revision;time=0;}loop=repeats;
 };
 PlayerActionInput action;action.alive=health>0;action.hitLocked=hitLock>0;action.swimming=input.swimming;
 action.moving=input.moving;action.sprinting=input.sprinting;action.crouching=input.crouching;
 action.attackAccepted=attackAccepted;action.jumpPressed=input.jumpPressed;action.swordDrawn=sword.drawn;action.attackDuration=attackClipDuration;
 playerActions.Tick(dt,action);playerClip=playerActions.Clip();playerClipRevision=playerActions.revision;
 playerClipTime=playerActions.clipTime;playerClipLoop=playerActions.Loop();playerTransition=playerActions.Transition();
 for(auto& enemy:enemies){enemy.clipTime+=dt;if(!enemy.visible)continue;
  const char* clip="Idle_Loop";bool repeat=true;
  if(!enemy.alive){clip="Death01";repeat=false;}
  else if(enemy.hitLock>0){clip="Hit_Chest";repeat=false;}
  else if(enemy.attackAge<enemyAttackClipDuration){clip="Punch_Jab";repeat=false;}
  else if(std::abs(enemy.desiredVelocity.x)+std::abs(enemy.desiredVelocity.z)>.001f)clip="Walk_Loop";
  choose(enemy.clip,enemy.clipRevision,enemy.clipTime,enemy.clipLoop,clip,repeat,enemy.attackAge==0);
  enemy.transition=!enemy.alive?.12f:(enemy.hitLock>0?.045f:(enemy.attackAge<enemyAttackClipDuration?.07f:.18f));
 }
}
} // namespace ohos_port
