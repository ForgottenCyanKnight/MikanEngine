#include "OhosPrototypeRules.h"

#include "Core/SaveSystem.h"

#include <json.hpp>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>
#include <utility>

namespace OhosPrototype {
namespace {

constexpr int kMaxQuantity = 1'000'000;
constexpr std::size_t kMaxSaves = 1024;
constexpr std::size_t kMaxLegacyBytes = 1024 * 1024;
constexpr std::size_t kMaxJsonBytes = 4 * kMaxLegacyBytes;

using Json = nlohmann::json;

bool IsItem(int item)
{
    return item >= 0 && item < kItemDefCount;
}

int FindBagCell(const Inventory& inventory, int item)
{
    for (int cell = 0; cell < kBagCapacity; ++cell) {
        if (inventory.bag[cell].defId == item) return cell;
    }
    return kNoItem;
}

bool IsScenePath(std::string_view path)
{
    return path.size() <= 240 && path.starts_with("scenes/") && path.ends_with(".json") &&
           path.find("..") == std::string_view::npos && path.find_first_of("\\:\r\n\t") == std::string_view::npos &&
           path.find('\0') == std::string_view::npos;
}

bool ValidRecord(const SaveRecord& record)
{
    if (record.id == 0 || record.id == std::numeric_limits<unsigned>::max() ||
        record.savedAt <= 0 || !IsScenePath(record.scene) || !record.inventory.Valid()) {
        return false;
    }
    for (float value : {record.x, record.y, record.z, record.yaw, record.health, record.seconds}) {
        if (!std::isfinite(value) || std::fabs(value) > 1'000'000.0f) return false;
    }
    return record.health > 0 && record.health <= 100 && record.gold >= 0 && record.gold <= 10'000'000 &&
           record.ammo >= 0 && record.ammo <= 12 && record.reserve >= 0 && record.reserve <= kMaxQuantity &&
           record.weapon >= -1 && record.weapon <= 1 && record.checkpoint >= 0 && record.checkpoint <= 15 &&
           record.falls >= 0 && record.seconds >= 0 && record.courseRevision >= 0 && record.courseRevision <= 100'000;
}

void SortSaves(std::vector<SaveRecord>& records)
{
    std::sort(records.begin(), records.end(), [](const SaveRecord& left, const SaveRecord& right) {
        if (left.savedAt != right.savedAt) return left.savedAt > right.savedAt;
        return left.id > right.id;
    });
}

bool AddRecord(std::vector<SaveRecord>& records, SaveRecord record)
{
    if (records.size() >= kMaxSaves || !ValidRecord(record) ||
        std::any_of(records.begin(), records.end(), [&](const SaveRecord& old) { return old.id == record.id; })) {
        return false;
    }
    records.push_back(std::move(record));
    return true;
}

std::uint32_t Checksum(std::string_view bytes)
{
    // FNV-1a, also used by the original OHOS save banks.
    std::uint32_t hash = 2166136261u;
    for (unsigned char byte : bytes) hash = (hash ^ byte) * 16777619u;
    return hash;
}

Json EncodeRecord(const SaveRecord& r)
{
    Json bag = Json::array();
    for (const auto& item : r.inventory.bag) bag.push_back({item.defId, item.count});
    const auto& growth = r.inventory.growth;
    return {
        {"id", r.id}, {"savedAt", r.savedAt}, {"scene", r.scene},
        {"position", {r.x, r.y, r.z}}, {"yaw", r.yaw}, {"health", r.health},
        {"gold", r.gold}, {"ammo", r.ammo}, {"reserve", r.reserve}, {"weapon", r.weapon},
        {"checkpoint", r.checkpoint}, {"falls", r.falls}, {"seconds", r.seconds},
        {"gateOpen", r.gateOpen}, {"chestOpened", r.chestOpened}, {"enemyDead", r.enemyDead},
        {"parkourRewardClaimed", r.parkourRewardClaimed}, {"courseRevision", r.courseRevision},
        {"inventory", {{"bag", std::move(bag)}, {"equipped", r.inventory.equipped},
            {"growth", {{"level", growth.level}, {"xp", growth.xp}, {"points", growth.points},
                {"strength", growth.strength}, {"defense", growth.defense}, {"agility", growth.agility}}}}},
    };
}

bool DecodeRecord(const Json& data, SaveRecord& record)
{
    data.at("id").get_to(record.id);
    data.at("savedAt").get_to(record.savedAt);
    data.at("scene").get_to(record.scene);
    const auto& position = data.at("position");
    if (!position.is_array() || position.size() != 3) return false;
    position[0].get_to(record.x);
    position[1].get_to(record.y);
    position[2].get_to(record.z);
    data.at("yaw").get_to(record.yaw);
    data.at("health").get_to(record.health);
    data.at("gold").get_to(record.gold);
    data.at("ammo").get_to(record.ammo);
    data.at("reserve").get_to(record.reserve);
    data.at("weapon").get_to(record.weapon);
    data.at("checkpoint").get_to(record.checkpoint);
    data.at("falls").get_to(record.falls);
    data.at("seconds").get_to(record.seconds);
    data.at("gateOpen").get_to(record.gateOpen);
    data.at("chestOpened").get_to(record.chestOpened);
    data.at("enemyDead").get_to(record.enemyDead);
    data.at("parkourRewardClaimed").get_to(record.parkourRewardClaimed);
    data.at("courseRevision").get_to(record.courseRevision);

    const auto& inventory = data.at("inventory");
    const auto& bag = inventory.at("bag");
    const auto& equipped = inventory.at("equipped");
    if (!bag.is_array() || bag.size() != kBagCapacity || !equipped.is_array() || equipped.size() != kSlotCount) {
        return false;
    }
    for (int cell = 0; cell < kBagCapacity; ++cell) {
        if (!bag[cell].is_array() || bag[cell].size() != 2) return false;
        bag[cell][0].get_to(record.inventory.bag[cell].defId);
        bag[cell][1].get_to(record.inventory.bag[cell].count);
    }
    equipped.get_to(record.inventory.equipped);
    const auto& growth = inventory.at("growth");
    growth.at("level").get_to(record.inventory.growth.level);
    growth.at("xp").get_to(record.inventory.growth.xp);
    growth.at("points").get_to(record.inventory.growth.points);
    growth.at("strength").get_to(record.inventory.growth.strength);
    growth.at("defense").get_to(record.inventory.growth.defense);
    growth.at("agility").get_to(record.inventory.growth.agility);
    return true;
}

bool DecodeJsonBank(const std::string& bytes, std::uint64_t& sequence, std::vector<SaveRecord>& records)
{
    if (bytes.size() > kMaxJsonBytes) return false;
    try {
        const auto envelope = Json::parse(bytes);
        if (envelope.at("schemaVersion") != 1) return false;
        sequence = envelope.at("sequence").get<std::uint64_t>();
        const auto& payload = envelope.at("records").get_ref<const std::string&>();
        if (sequence == 0 || envelope.at("checksum") != Checksum(payload)) return false;
        const auto data = Json::parse(payload);
        if (!data.is_array() || data.size() > kMaxSaves) return false;
        for (const auto& serialized : data) {
            SaveRecord record;
            if (!DecodeRecord(serialized, record) || !AddRecord(records, std::move(record))) return false;
        }
        return true;
    } catch (const Json::exception&) {
        return false;
    }
}

bool DecodeLegacyBank(const std::filesystem::path& path, std::uint64_t& sequence, std::vector<SaveRecord>& records)
{
    std::error_code error;
    const auto length = std::filesystem::file_size(path, error);
    if (error || length > kMaxLegacyBytes) return false;
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::string bytes(static_cast<std::size_t>(length), '\0');
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return false;
    const auto newline = bytes.find('\n');
    if (newline == std::string::npos) return false;

    std::istringstream header(bytes.substr(0, newline));
    header.imbue(std::locale::classic());
    std::string magic;
    std::uint32_t hash = 0;
    if (!(header >> magic >> sequence >> hash) || sequence == 0 ||
        (magic != "MIKAN_SAVES_V1" && magic != "MIKAN_SAVES_V2" && magic != "MIKAN_SAVES_V3")) {
        return false;
    }
    const std::string body = bytes.substr(newline + 1);
    if (Checksum(body) != hash) return false;
    std::istringstream in(body);
    in.imbue(std::locale::classic());
    std::size_t count = 0;
    if (!(in >> count) || count > kMaxSaves) return false;
    for (std::size_t index = 0; index < count; ++index) {
        SaveRecord r;
        if (!(in >> r.id >> r.savedAt >> r.scene >> r.x >> r.y >> r.z >> r.yaw >> r.health >> r.gold >>
              r.ammo >> r.reserve >> r.weapon >> r.checkpoint >> r.falls >> r.seconds >>
              r.gateOpen >> r.chestOpened >> r.enemyDead)) return false;
        for (auto& cell : r.inventory.bag) {
            if (!(in >> cell.defId >> cell.count)) return false;
        }
        for (int& item : r.inventory.equipped) {
            if (!(in >> item)) return false;
        }
        if (magic != "MIKAN_SAVES_V1" && !(in >> r.parkourRewardClaimed >> r.courseRevision)) return false;
        if (magic == "MIKAN_SAVES_V3") {
            auto& growth = r.inventory.growth;
            if (!(in >> growth.level >> growth.xp >> growth.points >> growth.strength >> growth.defense >> growth.agility)) {
                return false;
            }
        }
        if (!AddRecord(records, std::move(r))) return false;
    }
    in >> std::ws;
    return in.eof();
}

} // namespace

int Growth::Required() const { return 60 + (level - 1) * 40; }

void Growth::Gain(int amount)
{
    if (amount <= 0 || !Valid() || level >= 50) return;
    auto remaining = static_cast<long long>(xp) + amount;
    while (level < 50 && remaining >= Required()) {
        remaining -= Required();
        ++level;
        points += 3;
    }
    xp = level == 50 ? 0 : static_cast<int>(remaining);
}

bool Growth::Spend(int stat)
{
    if (points <= 0 || stat < 0 || stat > 2) return false;
    int* stats[] = {&strength, &defense, &agility};
    ++*stats[stat];
    --points;
    return true;
}

bool Growth::Valid() const
{
    return level >= 1 && level <= 50 && xp >= 0 && xp < Required() && (level < 50 || xp == 0) &&
           points >= 0 && points <= 147 && strength >= 0 && strength <= 147 && defense >= 0 && defense <= 147 &&
           agility >= 0 && agility <= 147 && points + strength + defense + agility == (level - 1) * 3;
}

Inventory::Inventory()
{
    equipped.fill(kNoItem);
    for (int item = 0; item < kItemDefCount; ++item) bag[item] = {item, item == kPotion ? 3 : 1};
}

const ItemDef* Inventory::DefOf(int cell) const
{
    if (cell < 0 || cell >= kBagCapacity || bag[cell].count <= 0) return nullptr;
    const int item = bag[cell].defId;
    return IsItem(item) ? &kItemDefs[item] : nullptr;
}

const ItemDef* Inventory::EquippedDef(int slot) const
{
    if (slot < 0 || slot >= kSlotCount) return nullptr;
    const int item = equipped[slot];
    return IsItem(item) ? &kItemDefs[item] : nullptr;
}

int Inventory::TargetSlot(int cell) const
{
    const auto* item = DefOf(cell);
    return item && item->slot != SlotType::Count ? static_cast<int>(item->slot) : kNoItem;
}

bool Inventory::AddItem(int item, int count)
{
    if (!IsItem(item) || count <= 0 || count > kMaxQuantity) return false;
    const int stack = kItemDefs[item].maxCount > 1 ? FindBagCell(*this, item) : kNoItem;
    if (stack != kNoItem && bag[stack].count <= kMaxQuantity - count) {
        bag[stack].count += count;
        return true;
    }
    const int free = FindBagCell(*this, kNoItem);
    if (free == kNoItem) return false;
    bag[free] = {item, count};
    return true;
}

bool Inventory::TapBag(int cell)
{
    const auto* item = DefOf(cell);
    if (!item) return false;
    if (item->slot == SlotType::Count) {
        if (--bag[cell].count == 0) bag[cell] = {};
        return true;
    }
    const int slot = static_cast<int>(item->slot);
    const int oldItem = std::exchange(equipped[slot], bag[cell].defId);
    bag[cell] = oldItem == kNoItem ? BagEntry{} : BagEntry{oldItem, 1};
    return true;
}

bool Inventory::TapEquip(int slot)
{
    if (!EquippedDef(slot)) return false;
    const int free = FindBagCell(*this, kNoItem);
    if (free == kNoItem) return false;
    bag[free] = {std::exchange(equipped[slot], kNoItem), 1};
    return true;
}

bool Inventory::HasPistol() const { return equipped[static_cast<int>(SlotType::Weapon)] == kPistol; }
bool Inventory::HasSword() const { return equipped[static_cast<int>(SlotType::Melee)] == kSword; }
bool Inventory::PistolInBag() const { return FindBagCell(*this, kPistol) != kNoItem; }
bool Inventory::SwordInBag() const { return FindBagCell(*this, kSword) != kNoItem; }

void Inventory::EquipPistol()
{
    if (!HasPistol()) TapBag(FindBagCell(*this, kPistol));
}

void Inventory::EquipSword()
{
    if (!HasSword()) TapBag(FindBagCell(*this, kSword));
}

int Inventory::PotionCount() const
{
    int count = 0;
    for (const auto& item : bag) {
        if (item.defId == kPotion) count += item.count;
    }
    return count;
}

bool Inventory::UsePotion(float& health, float maximum)
{
    if (health <= 0.0f || health >= maximum) return false;
    if (!TapBag(FindBagCell(*this, kPotion))) return false;
    health = std::min(maximum, health + 30.0f);
    return true;
}

Bonuses Inventory::Stats(int activeWeapon) const
{
    Bonuses result;
    for (int slot = 0; slot < kSlotCount; ++slot) {
        const auto* item = EquippedDef(slot);
        if (!item) continue;
        if ((item->slot == SlotType::Weapon || item->slot == SlotType::Melee) && equipped[slot] != activeWeapon) continue;
        result.attack *= item->attack;
        result.defense *= item->defense;
        result.speed *= item->speed;
    }
    result.attack *= 1.0f + 0.05f * growth.strength;
    result.defense *= 1.0f + 0.05f * growth.defense;
    result.speed *= 1.0f + 0.02f * growth.agility;
    return result;
}

bool Inventory::Valid() const
{
    if (!growth.Valid()) return false;
    for (const auto& cell : bag) {
        if (cell.count < 0 || cell.count > kMaxQuantity ||
            (cell.count == 0 ? cell.defId != kNoItem : !IsItem(cell.defId))) return false;
    }
    for (int slot = 0; slot < kSlotCount; ++slot) {
        const int item = equipped[slot];
        if (item != kNoItem && (!IsItem(item) || static_cast<int>(kItemDefs[item].slot) != slot)) return false;
    }
    return true;
}

PurchaseResult BuyItem(Inventory& inventory, int& gold, int& reserve, int shopIndex)
{
    if (shopIndex < 0 || shopIndex >= kShopItemCount) return PurchaseResult::InvalidItem;
    const auto& item = kShopItems[shopIndex];
    if (gold < item.price) return PurchaseResult::NotEnoughGold;
    if (item.ammo > 0) {
        if (reserve < 0 || reserve > kMaxQuantity - item.ammo) return PurchaseResult::InvalidItem;
        reserve += item.ammo;
    } else if (!inventory.AddItem(item.itemId)) {
        return PurchaseResult::BagFull;
    }
    gold -= item.price;
    return PurchaseResult::Purchased;
}

bool ParkourProgress::Update(const ParkourCourse& course, glm::vec3 position, bool grounded, float dt)
{
    if (!course.enabled || course.checkpoints.empty()) return false;
    if (!finished && std::isfinite(dt) && dt > 0.0f) seconds += dt;
    if (position.y < course.fallY) {
        ++falls;
        return true;
    }
    if (!grounded || finished || checkpoint >= course.checkpoints.size() - 1) return false;
    const auto& next = course.checkpoints[checkpoint + 1];
    const glm::vec3 delta = position - next.spawn;
    if (std::fabs(delta.x) <= next.halfExtents.x && std::fabs(delta.y) <= next.halfExtents.y &&
        std::fabs(delta.z) <= next.halfExtents.z) {
        ++checkpoint;
        finished = checkpoint + 1 == course.checkpoints.size();
    }
    return false;
}

int ParkourProgress::ClaimCompletionReward(const ParkourCourse& course)
{
    if (!finished || rewardClaimed || !course.enabled) return 0;
    rewardClaimed = true;
    return course.completionReward;
}

int ArenaWaves::Update(float dt, int alive, int visible)
{
    if (complete || alive > 0 || visible > 0 || !std::isfinite(dt) || dt <= 0.0f) return 0;
    if (wave >= 4) {
        complete = true;
        return 0;
    }
    countdown = std::max(0.0f, countdown - std::min(dt, 0.1f));
    if (countdown > 0.0f) return 0;
    countdown = 3.0f;
    return ++wave;
}

std::string FormatSaveDate(long long timestamp)
{
    const auto time = static_cast<std::time_t>(timestamp);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &time) != 0) return {};
#else
    if (!localtime_r(&time, &local)) return {};
#endif
    char text[32]{};
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local);
    return text;
}

SaveStore::SaveStore(std::string slotPrefix) : slotPrefix_(std::move(slotPrefix)) {}

std::string SaveStore::Slot(unsigned bank) const { return slotPrefix_ + "_" + std::to_string(bank); }

bool SaveStore::Open()
{
    records.clear();
    sequence_ = 0;
    bool hasAnyBank = false;
    for (unsigned bank = 0; bank < 2; ++bank) {
        const auto slot = Slot(bank);
        const auto bytes = Save::Load(slot);
        hasAnyBank = hasAnyBank || bytes.has_value() || Save::Exists(slot);
        if (!bytes) continue;
        std::vector<SaveRecord> candidate;
        std::uint64_t sequence = 0;
        if (DecodeJsonBank(*bytes, sequence, candidate) && sequence > sequence_) {
            sequence_ = sequence;
            records = std::move(candidate);
        }
    }
    SortSaves(records);
    ready_ = !hasAnyBank || sequence_ > 0;
    return ready_;
}

unsigned SaveStore::NextId() const
{
    unsigned next = 1;
    for (const auto& record : records) next = std::max(next, record.id + 1);
    return next;
}

const SaveRecord* SaveStore::Find(unsigned id) const
{
    const auto match = std::find_if(records.begin(), records.end(), [id](const SaveRecord& r) { return r.id == id; });
    return match == records.end() ? nullptr : &*match;
}

bool SaveStore::Put(const SaveRecord& record)
{
    if (!ready_ || !ValidRecord(record)) return false;
    auto next = records;
    const auto match = std::find_if(next.begin(), next.end(), [&](const SaveRecord& r) { return r.id == record.id; });
    if (match != next.end()) *match = record;
    else if (!AddRecord(next, record)) return false;
    return Commit(std::move(next));
}

bool SaveStore::Remove(unsigned id)
{
    if (!ready_) return false;
    auto next = records;
    if (std::erase_if(next, [id](const SaveRecord& r) { return r.id == id; }) == 0) return false;
    return Commit(std::move(next));
}

bool SaveStore::ImportLegacy(const std::filesystem::path& directory)
{
    if (!ready_) return false;
    std::uint64_t latest = 0;
    std::vector<SaveRecord> imported;
    for (unsigned bank = 0; bank < 2; ++bank) {
        std::uint64_t sequence = 0;
        std::vector<SaveRecord> candidate;
        if (DecodeLegacyBank(directory / ("saves" + std::to_string(bank) + ".dat"), sequence, candidate) && sequence > latest) {
            latest = sequence;
            imported = std::move(candidate);
        }
    }
    if (latest == 0) return false;
    auto next = records;
    for (auto& record : imported) {
        if (!Find(record.id) && !AddRecord(next, std::move(record))) return false;
    }
    if (next.size() == records.size()) return true;
    return Commit(std::move(next));
}

bool SaveStore::Commit(std::vector<SaveRecord> next)
{
    if (sequence_ == std::numeric_limits<std::uint64_t>::max()) return false;
    SortSaves(next);
    Json data = Json::array();
    for (const auto& record : next) data.push_back(EncodeRecord(record));
    const std::string recordsJson = data.dump();
    const std::uint64_t sequence = sequence_ + 1;
    const Json envelope = {{"schemaVersion", 1}, {"sequence", sequence},
                           {"checksum", Checksum(recordsJson)}, {"records", recordsJson}};
    const std::string text = envelope.dump();
    if (text.size() > kMaxJsonBytes || !Save::Save(Slot(static_cast<unsigned>(sequence % 2)), text)) return false;
    sequence_ = sequence;
    records = std::move(next);
    return true;
}

} // namespace OhosPrototype
