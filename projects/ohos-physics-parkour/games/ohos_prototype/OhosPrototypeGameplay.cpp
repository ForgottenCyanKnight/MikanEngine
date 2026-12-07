#include "OhosPrototypeGame.h"

#include "Core/AudioManager.h"
#include "Core/InputGlobals.h"
#include "Core/PhysicsGlobals.h"
#include "ECS/Coordinator.h"
#include "ECS/SceneECS.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace ohos_prototype {
namespace {

using OhosPrototype::kPistol;
using OhosPrototype::kSword;

constexpr const char* kActorClips[] = {
    "A_TPose", "Crouch_Fwd_Loop", "Crouch_Idle_Loop", "Dance_Loop", "Death01",
    "Driving_Loop", "Fixing_Kneeling", "Hit_Chest", "Hit_Head", "Idle_Loop",
    "Idle_Talking_Loop", "Idle_Torch_Loop", "Interact", "Jog_Fwd_Loop", "Jump_Land",
    "Jump_Loop", "Jump_Start", "PickUp_Table", "Pistol_Aim_Down", "Pistol_Aim_Neutral",
    "Pistol_Aim_Up", "Pistol_Idle_Loop", "Pistol_Reload", "Pistol_Shoot", "Punch_Cross",
    "Punch_Enter", "Punch_Jab", "Push_Loop", "Roll", "Roll_RM", "Sitting_Enter",
    "Sitting_Exit", "Sitting_Idle_Loop", "Sitting_Talking_Loop", "Spell_Simple_Enter",
    "Spell_Simple_Exit", "Spell_Simple_Idle_Loop", "Spell_Simple_Shoot", "Sprint_Loop",
    "Swim_Fwd_Loop", "Swim_Idle_Loop", "Sword_Attack", "Sword_Attack_RM", "Sword_Idle",
    "Walk_Formal_Loop", "Walk_Loop"
};

struct RayTarget {
    glm::vec3 origin;
    glm::vec3 direction;

    float HitDistance(glm::vec3 center) const {
        const glm::vec3 offset = center - origin;
        const float along = glm::dot(offset, direction);
        const float sideSquared = glm::dot(offset, offset) - along * along;
        if (along < 0.0f || sideSquared > 0.44f * 0.44f) return 60.0f;
        return along - std::sqrt(std::max(0.0f, 0.44f * 0.44f - sideSquared));
    }
};

void Tick(float& time, float dt) {
    time = std::max(0.0f, time - dt);
}

} // namespace

void PrototypeGame::UpdateWorkshop(float dt) {
    if (!g_PhysicsSystemPtr) return;
    platformTime_ += dt;
    auto& scene = ECS::SceneECS::GetInstance();
    if (crate_.entity != ECS::INVALID_ENTITY) {
        const glm::vec3 position = scene.GetPosition(crate_.entity);
        const glm::vec3 delta = position - scene_.plate;
        const bool pressed = std::abs(delta.x) < 0.55f && std::abs(delta.z) < 0.65f &&
                             std::abs(delta.y - scene_.crateHalfHeight) < 0.2f;
        if (position.y < -5.0f) {
            scene.SetPosition(crate_.entity, crate_.start);
            g_PhysicsSystemPtr->SetRigidBodyPosition(crate_.entity, crate_.start);
            g_PhysicsSystemPtr->SetLinearVelocity(crate_.entity, {});
        }
        plateTime_ = pressed ? plateTime_ + dt : 0.0f;
        if (!gateOpen_ && plateTime_ >= 0.6f) {
            gateOpen_ = true;
            SDL_Log("[OHOS Prototype] workshop gate latched");
        }
    }

    if (gateOpen_) {
        gateHeight_ = std::min(3.8f, gateHeight_ + 1.8f * dt);
        workshopTime_ += dt;
    }
    if (gate_.entity != ECS::INVALID_ENTITY)
        g_PhysicsSystemPtr->MoveKinematic(gate_.entity, gate_.start + glm::vec3(0.0f, gateHeight_, 0.0f), dt);
    if (lift_.entity != ECS::INVALID_ENTITY) {
        const float travel = scene_.liftTravel;
        const float phase = std::fmod(std::max(0.0f, workshopTime_ - 3.0f), 2.0f * travel + 2.0f);
        const float height = phase < 1.0f ? 0.0f : phase < 1.0f + travel ? phase - 1.0f :
            phase < 2.0f + travel ? travel : 2.0f + 2.0f * travel - phase;
        g_PhysicsSystemPtr->MoveKinematic(lift_.entity, lift_.start + glm::vec3(0.0f, height, 0.0f), dt);
    }
    for (std::size_t i = 0; i < platforms_.size(); ++i) {
        const auto& body = platforms_[i];
        if (body.entity == ECS::INVALID_ENTITY) continue;
        const auto& motion = scene_.platforms[i];
        const float half = motion.period * 0.5f;
        const float phase = std::fmod(platformTime_, motion.period);
        const float blend = phase < half ? std::clamp((phase - 1.0f) / (half - 1.0f), 0.0f, 1.0f) :
            1.0f - std::clamp((phase - half - 1.0f) / (half - 1.0f), 0.0f, 1.0f);
        g_PhysicsSystemPtr->MoveKinematic(body.entity, body.start + motion.travel * blend, dt);
    }
}

void PrototypeGame::UpdateSceneGameplay(float dt) {
    const glm::vec3 position = PlayerPosition();
    if (scene_.parkour.enabled) {
        const auto previous = progress_.checkpoint;
        if (progress_.Update(scene_.parkour, position, Grounded(), dt)) {
            Teleport(scene_.parkour.checkpoints[progress_.checkpoint].spawn);
            Notify("已返回检查点");
            SDL_Log("[OHOS Prototype] parkour respawn checkpoint=%zu falls=%d",
                    progress_.checkpoint, progress_.falls);
            return;
        }
        if (previous != progress_.checkpoint)
            SDL_Log("[OHOS Prototype] parkour checkpoint=%zu finished=%d", progress_.checkpoint, progress_.finished);
        const int reward = progress_.ClaimCompletionReward(scene_.parkour);
        if (reward > 0) {
            gold_ += reward;
            inventory_.growth.Gain(reward);
            Notify("跑酷通关 · 金币 +" + std::to_string(reward));
        }
    } else if (position.y < (scene_.gate ? -5.0f : -25.0f)) {
        Teleport(scene_.spawn);
        return;
    }

    Tick(portalDelay_, dt);
    if (portalDelay_ > 0.0f || health_ <= 0.0f) return;
    for (const auto& portal : scene_.portals) {
        if (!InCylinder(position, portal.position, portal.radius, 1.5f)) continue;
        const auto before = scene_.name;
        const auto target = portal.target;
        if (ChangeScene(target)) {
            Teleport(scene_.spawn);
            SDL_Log("[OHOS Prototype] portal %s -> %s", before.c_str(), target.c_str());
        } else {
            portalDelay_ = 2.5f;
        }
        return;
    }
}

void PrototypeGame::SetAnimation(ECS::Entity entity, const char* clip, bool loop) {
    auto& ecs = ECS::Coordinator::GetInstance();
    if (entity == ECS::INVALID_ENTITY || !ecs.HasComponent<ECS::AnimatorComponent>(entity)) return;
    auto& animator = ecs.GetComponent<ECS::AnimatorComponent>(entity);
    const auto match = std::find(std::begin(kActorClips), std::end(kActorClips), std::string_view(clip));
    if (match == std::end(kActorClips)) return;
    const int index = static_cast<int>(std::distance(std::begin(kActorClips), match));
    if (animator.clipIndex == index && animator.loop == loop) return;
    animator.clipIndex = index;
    animator.loop = loop;
    animator.playing = true;
}

void PrototypeGame::UpdatePlayerAnimation(float dt) {
    if (!g_PhysicsSystemPtr) return;
    Tick(animationTime_, dt);
    Tick(attackInvulnerable_, dt);
    const auto velocity = g_PhysicsSystemPtr->GetLinearVelocity(player_);
    const float speed = glm::length(glm::vec2(velocity.x, velocity.z));
    const bool inWater = g_PhysicsSystemPtr->IsEntityInWater(player_);
    if (inWater && !swimming_) Sound("ohos_splash", 0.65f);
    swimming_ = inWater;
    auto& scene = ECS::SceneECS::GetInstance();
    glm::vec3 facing = velocity;
    if (weapon_ == kPistol && aiming_ && camera_ != ECS::INVALID_ENTITY)
        facing = -glm::vec3(scene.GetWorldMatrix(camera_)[2]);
    if (glm::length(glm::vec2(facing.x, facing.z)) > 0.10f) {
        const auto current = glm::vec3(scene.GetWorldMatrix(player_)[2]);
        const float yaw = std::atan2(current.x, current.z);
        const float angularDelta = std::remainder(std::atan2(facing.x, facing.z) - yaw, glm::two_pi<float>());
        const float newYaw = yaw + std::clamp(angularDelta, -12.0f * dt, 12.0f * dt);
        g_PhysicsSystemPtr->SetRigidBodyOrientation(player_, glm::angleAxis(newYaw, glm::vec3(0, 1, 0)));
    }
    const char* clip = "Idle_Loop";
    bool loop = true;
    if (health_ <= 0.0f) {
        clip = "Death01"; loop = false;
    } else if (hitDelay_ > 0.12f) {
        clip = "Hit_Chest"; loop = false;
    } else if (swimming_) {
        clip = speed > 0.1f ? "Swim_Fwd_Loop" : "Swim_Idle_Loop";
    } else if (reloadRemaining_ > 0.0f) {
        clip = "Pistol_Reload"; loop = false;
    } else if (weapon_ == kPistol && shotAge_ < 0.3f) {
        clip = "Pistol_Shoot"; loop = false;
    } else if (animationTime_ > 0.0f) {
        clip = weapon_ == kSword ? "Sword_Attack" : "Punch_Cross"; loop = false;
    } else if (velocity.y > 0.5f || velocity.y < -0.7f) {
        clip = velocity.y > 2.8f ? "Jump_Start" : "Jump_Loop";
        loop = velocity.y <= 2.8f;
    } else if (crouch_) {
        clip = speed > 0.1f ? "Crouch_Fwd_Loop" : "Crouch_Idle_Loop";
    } else if (speed > 0.15f) {
        clip = (sprint_ || g_InputController.IsKeyDown(SDL_SCANCODE_LCTRL)) ? "Sprint_Loop" : "Walk_Loop";
    } else if (weapon_ == kPistol) {
        clip = aiming_ ? "Pistol_Aim_Neutral" : "Pistol_Idle_Loop";
    } else if (weapon_ == kSword) {
        clip = "Sword_Idle";
    }
    SetAnimation(playerVisual_, clip, loop);
}

void PrototypeGame::Sound(const char* name, float volume) const {
    if (audioLoaded_ && !testStarted_) AudioManager::GetInstance().PlayAudio(name, volume);
}

void PrototypeGame::SpawnWave(int count) {
    auto& scene = ECS::SceneECS::GetInstance();
    for (int i = 0; i < count && i < static_cast<int>(actors_.size()); ++i) {
        auto& actor = actors_[i];
        if (actor.entity == ECS::INVALID_ENTITY) continue;
        const auto spawn = scene_.arenaGates[(i + count - 1) % scene_.arenaGates.size()];
        scene.SetPosition(actor.entity, spawn - glm::vec3(0.0f, kVisualOrigin, 0.0f));
        scene.SetVisible(actor.entity, true);
        SetAnimation(actor.entity, "Idle_Loop");
        actor.health = 100.0f;
        actor.attackDelay = 0.7f + 0.2f * i;
        actor.hitDelay = actor.deathTime = 0.0f;
    }
    SDL_Log("[OHOS Prototype] arena wave=%d enemies=%d", waves_.wave, count);
}

void PrototypeGame::UpdateCombat(float dt) {
    if (!g_PhysicsSystemPtr) return;
    Tick(hitDelay_, dt);
    Tick(attackDelay_, dt);
    shotAge_ += dt;
    const bool attackPressed = std::exchange(attack_, false);
    const bool allowed = hitDelay_ < 0.12f && !g_PhysicsSystemPtr->IsEntityInWater(player_);
    auto& scene = ECS::SceneECS::GetInstance();
    const auto player = PlayerPosition();

    Actor* target = nullptr;
    if (weapon_ == kPistol && allowed) {
        if (reloadRemaining_ > 0.0f) {
            Tick(reloadRemaining_, dt);
            if (reloadRemaining_ <= 0.0f) {
                const int taken = std::min(12 - ammo_, reserve_);
                ammo_ += taken;
                reserve_ -= taken;
            }
        } else if (ammo_ == 0 && reserve_ > 0 && shotAge_ >= 0.3f) {
            reloadRemaining_ = 1.666667f;
        } else if (attackPressed && attackDelay_ <= 0.0f && ammo_ > 0) {
            --ammo_;
            shotAge_ = 0.0f;
            attackDelay_ = 0.35f;
            Sound("ohos_pistol", 0.65f);

            if (camera_ != ECS::INVALID_ENTITY) {
                const glm::mat4 camera = scene.GetWorldMatrix(camera_);
                const RayTarget ray{glm::vec3(camera[3]), glm::normalize(-glm::vec3(camera[2]))};
                const glm::vec3 rayEnd = ray.origin + ray.direction * 60.0f;
                float closest = g_PhysicsSystemPtr->CastSolidRay(ray.origin, rayEnd, player_) * 60.0f;
                for (auto& actor : actors_) {
                    if (actor.health <= 0.0f) continue;
                    const float distance = ray.HitDistance(scene.GetPosition(actor.entity) +
                                                           glm::vec3(0.0f, 1.08f, 0.0f));
                    if (distance >= closest) continue;
                    if (g_PhysicsSystemPtr->CastSolidRay(player, ray.origin + ray.direction * distance, player_) < 0.99f)
                        continue;
                    closest = distance;
                    target = &actor;
                }
            }
        }
    }

    const bool melee = weapon_ != kPistol && allowed && attackPressed && attackDelay_ <= 0.0f;
    if (melee) {
        animationTime_ = attackDelay_ = 0.87f;
        attackInvulnerable_ = 0.20f;
        if (weapon_ == kSword) Sound("ohos_sword", 0.65f);
    }
    if (scene_.arenaGates.empty()) return;

    int alive = 0;
    int visible = 0;
    for (auto& actor : actors_) {
        if (actor.entity == ECS::INVALID_ENTITY || !scene.IsVisible(actor.entity)) continue;
        if (actor.health <= 0.0f) {
            actor.deathTime += dt;
            if (actor.deathTime >= 2.05f) scene.SetVisible(actor.entity, false);
            else ++visible;
            continue;
        }

        ++visible;
        Tick(actor.attackDelay, dt);
        Tick(actor.hitDelay, dt);
        auto feet = scene.GetPosition(actor.entity);
        const glm::vec3 center = feet + glm::vec3(0.0f, kVisualOrigin, 0.0f);
        const glm::vec3 offset = player - center;
        const float distance = glm::length(glm::vec2(offset.x, offset.z));
        const bool hitMelee = melee && actor.hitDelay <= 0.0f &&
            distance <= (weapon_ == kSword ? 2.4f : 1.75f) && std::abs(offset.y) <= 1.5f &&
            g_PhysicsSystemPtr->CastSolidRay(player, center, player_) >= 0.98f;
        if (hitMelee || target == &actor) {
            actor.health = std::max(0.0f, actor.health - 25.0f * inventory_.Stats(weapon_).attack);
            actor.hitDelay = 0.45f;
            Sound("ohos_hit", 0.55f);
            if (actor.health <= 0.0f) {
                SetAnimation(actor.entity, "Death01", false);
                gold_ += 25;
                inventory_.growth.Gain(50);
                continue;
            }
        }
        ++alive;
        if (actor.hitDelay > 0.12f) {
            SetAnimation(actor.entity, "Hit_Chest", false);
            continue;
        }
        if (distance > 0.001f)
            scene.SetRotation(actor.entity, glm::angleAxis(std::atan2(offset.x, offset.z), glm::vec3(0, 1, 0)));
        if (distance > 1.45f) {
            const glm::vec3 direction = glm::vec3(offset.x, 0.0f, offset.z) / distance;
            if (g_PhysicsSystemPtr->CastSolidRay(center, center + direction * 0.5f, player_) >= 0.99f) {
                feet += direction * std::min(1.15f * dt, distance - 1.45f);
                const glm::vec3 top = feet + glm::vec3(0.0f, 0.5f, 0.0f);
                const glm::vec3 bottom = feet - glm::vec3(0.0f, 0.65f, 0.0f);
                const float ground = g_PhysicsSystemPtr->CastSolidRay(top, bottom, player_);
                if (ground < 1.0f) {
                    feet.y = glm::mix(top.y, bottom.y, ground);
                    scene.SetPosition(actor.entity, feet);
                }
                SetAnimation(actor.entity, "Walk_Loop");
            }
        } else if (actor.attackDelay <= 0.0f && health_ > 0.0f) {
            actor.attackDelay = 1.15f;
            SetAnimation(actor.entity, "Punch_Cross", false);
            if (hitDelay_ <= 0.0f && attackInvulnerable_ <= 0.0f && std::abs(offset.y) <= 1.5f &&
                g_PhysicsSystemPtr->CastSolidRay(center, player, player_) >= 0.98f) {
                health_ = std::max(0.0f, health_ - 8.0f / inventory_.Stats(weapon_).defense);
                hitDelay_ = 0.45f;
                Sound("ohos_hit", 0.7f);
                if (health_ <= 0.0f) {
                    aiming_ = false;
                    SetPlayerEnabled(false);
                }
            }
        } else if (actor.attackDelay < 0.4f) {
            SetAnimation(actor.entity, "Idle_Loop");
        }
    }
    const int count = waves_.Update(dt, alive, visible);
    if (count > 0) SpawnWave(count);
}

} // namespace ohos_prototype
