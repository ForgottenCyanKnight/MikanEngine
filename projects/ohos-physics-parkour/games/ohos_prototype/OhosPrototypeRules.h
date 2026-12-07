#pragma once

#include <glm/vec3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace OhosPrototype {

struct Growth {
    int level = 1;
    int xp = 0;
    int points = 0;
    int strength = 0;
    int defense = 0;
    int agility = 0;

    int Required() const;
    void Gain(int amount);
    bool Spend(int stat);
    bool Valid() const;
};

enum class SlotType { Weapon, Helmet, Armor, Melee, Count };

struct ItemDef {
    const char* name;
    SlotType slot;
    float color[3];
    int maxCount;
    float attack = 1.0f;
    float defense = 1.0f;
    float speed = 1.0f;
};

inline constexpr ItemDef kItemDefs[] = {
    {"手枪", SlotType::Weapon, {0.70f, 0.75f, 0.82f}, 1, 1.30f},
    {"铁盔", SlotType::Helmet, {0.60f, 0.64f, 0.70f}, 1, 1.0f, 1.15f},
    {"皮甲", SlotType::Armor, {0.55f, 0.38f, 0.22f}, 1, 1.0f, 1.25f, 1.05f},
    {"法袍", SlotType::Armor, {0.35f, 0.45f, 0.80f}, 1, 1.10f, 1.10f, 1.10f},
    {"药水", SlotType::Count, {0.85f, 0.30f, 0.35f}, 3},
    {"长剑", SlotType::Melee, {0.75f, 0.78f, 0.85f}, 1, 1.60f, 1.05f},
};
inline constexpr int kItemDefCount = 6;
inline constexpr int kSlotCount = static_cast<int>(SlotType::Count);
inline constexpr int kBagCapacity = 15;
inline constexpr int kNoItem = -1;
inline constexpr int kPistol = 0;
inline constexpr int kPotion = 4;
inline constexpr int kSword = 5;

struct BagEntry {
    int defId = kNoItem;
    int count = 0;
};

struct Bonuses {
    float attack = 1.0f;
    float defense = 1.0f;
    float speed = 1.0f;
};

struct Inventory {
    Growth growth;
    std::array<BagEntry, kBagCapacity> bag{};
    std::array<int, kSlotCount> equipped{};

    Inventory();
    const ItemDef* DefOf(int cell) const;
    const ItemDef* EquippedDef(int slot) const;
    int TargetSlot(int cell) const;
    bool AddItem(int item, int count = 1);
    bool TapBag(int cell);
    bool TapEquip(int slot);
    bool HasPistol() const;
    bool HasSword() const;
    bool PistolInBag() const;
    bool SwordInBag() const;
    void EquipPistol();
    void EquipSword();
    int PotionCount() const;
    bool UsePotion(float& health, float maximum);
    Bonuses Stats(int activeWeapon = kNoItem) const;
    bool Valid() const;
};

struct ShopItem {
    const char* name;
    int price;
    const char* description;
    int itemId;
    int ammo = 0;
};

inline constexpr ShopItem kShopItems[] = {
    {"药水", 50, "恢复 30 血量，放入背包", kPotion},
    {"弹药", 40, "手枪备弹 +12 发", kNoItem, 12},
    {"铁盔", 120, "防御 ×1.15，放入背包", 1},
    {"皮甲", 150, "防御 ×1.25，移速 ×1.05", 2},
    {"法袍", 200, "攻防移速 ×1.10", 3},
};
inline constexpr int kShopItemCount = 5;

enum class PurchaseResult { Purchased, NotEnoughGold, BagFull, InvalidItem };
PurchaseResult BuyItem(Inventory& inventory, int& gold, int& reserve, int shopIndex);

struct Checkpoint {
    glm::vec3 spawn{0.0f};
    glm::vec3 halfExtents{1.0f, 0.2f, 1.0f};
};

struct ParkourCourse {
    bool enabled = false;
    int revision = 1;
    float fallY = 0.0f;
    int completionReward = 0;
    std::vector<Checkpoint> checkpoints;
};

struct ParkourProgress {
    std::size_t checkpoint = 0;
    int falls = 0;
    float seconds = 0.0f;
    bool finished = false;
    bool rewardClaimed = false;

    // True requests a respawn at the current checkpoint without clearing progress.
    bool Update(const ParkourCourse& course, glm::vec3 position, bool grounded, float dt);
    int ClaimCompletionReward(const ParkourCourse& course);
};

struct ArenaWaves {
    int wave = 0;
    float countdown = 3.0f;
    bool complete = false;

    // Returns the actor count for a wave that has just started.
    int Update(float dt, int alive, int visible);
};

struct SaveRecord {
    unsigned id = 0;
    long long savedAt = 0;
    std::string scene = "scenes/main.json";
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float yaw = 0.0f;
    float health = 100.0f;
    float seconds = 0.0f;
    int gold = 0;
    int ammo = 12;
    int reserve = 24;
    int weapon = -1;
    int checkpoint = 0;
    int falls = 0;
    bool gateOpen = false;
    bool chestOpened = false;
    bool enemyDead = false;
    bool parkourRewardClaimed = false;
    int courseRevision = 0;
    Inventory inventory;
};

std::string FormatSaveDate(long long timestamp);

class SaveStore {
public:
    // Windows uses the engine's SaveSystem. The prefix keeps project slots isolated.
    explicit SaveStore(std::string slotPrefix = "ohos_prototype");

    bool Open();
    unsigned NextId() const;
    const SaveRecord* Find(unsigned id) const;
    bool Put(const SaveRecord& record);
    bool Remove(unsigned id);

    // Read an exported OHOS V1–V3 directory. Preserve any existing slots with matching IDs.
    bool ImportLegacy(const std::filesystem::path& directory);

    // Sorted newest first. Mutations invalidate pointers returned by Find().
    std::vector<SaveRecord> records;

private:
    bool Commit(std::vector<SaveRecord> next);
    std::string Slot(unsigned bank) const;

    std::string slotPrefix_;
    std::uint64_t sequence_ = 0;
    bool ready_ = false;
};

} // namespace OhosPrototype
