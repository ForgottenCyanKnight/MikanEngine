#pragma once

#include <SDL3/SDL_keycode.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

class Renderer2D;
namespace UI { struct UiDocument; }

namespace ohos_prototype {

enum class Screen { Title, Saves, Playing, Settings, Inventory, Growth, Shop, Retry };

enum class Action {
    None, NewGame, LoadSave, DeleteSave, Retry, ReturnToTitle, SaveAtPoint, OpenChest,
    UsePotion, ToggleSword, TogglePistol, EquipItem, UnequipItem, BuyItem, SpendPoint,
    AdjustSetting, Attack, Jump, Sprint, Interact, Reload, Aim, Crouch, OpenMinigames
};

enum class Setting : int { Fps, Sensitivity, Bloom, RenderScale, UiOpacity, ShadowQuality, Glass, Fxaa, Wireframe, Count };

struct Command {
    Action action = Action::None;
    int value = 0;
    int direction = 0;
};

struct SaveSlot {
    int id = 0;
    std::string scene;
    std::string date;
};

struct Item {
    int id = -1;
    std::string name;
    int count = 0;
    int price = 0;
    bool equipped = false;
    int slot = -1;
    int cell = -1;
    std::string description;
};

enum class MapMarkerKind { Enemy, Save, Portal, Checkpoint };
struct MapMarker {
    float x = 0.0f;
    float z = 0.0f;
    MapMarkerKind kind = MapMarkerKind::Portal;
};

struct MapFootprint {
    float x = 0.0f;
    float z = 0.0f;
    float halfWidth = 0.0f;
    float halfDepth = 0.0f;
};

struct View {
    std::string sceneTitle;
    std::string message;
    std::string objective;
    float hp = 100.0f;
    float maxHp = 100.0f;
    float seconds = 0.0f;
    float attackMultiplier = 1.0f;
    float defenseMultiplier = 1.0f;
    float speedMultiplier = 1.0f;
    float uiOpacity = 1.0f;
    float mapPlayerX = 0.0f;
    float mapPlayerZ = 0.0f;
    float mapPlayerYaw = 0.0f;
    float hitFlash = 0.0f;
    int gold = 0;
    int ammo = 0;
    int ammoCapacity = 12;
    int reserve = 0;
    int potions = 0;
    int checkpoint = 0;
    int checkpointCount = 0;
    int falls = 0;
    int wave = 0;
    int waveCount = 0;
    int enemiesRemaining = 0;
    int level = 1;
    int xp = 0;
    int xpRequired = 100;
    int points = 0;
    int strength = 0;
    int defense = 0;
    int agility = 0;
    int fps = 0;
    bool courseFinished = false;
    bool swordAvailable = false;
    bool swordDrawn = false;
    bool pistolAvailable = false;
    bool pistolEquipped = false;
    bool pistolReloading = false;
    bool aiming = false;
    bool nearSave = false;
    bool chestAvailable = false;
    bool savingOrLoading = false;
    bool glassEnabled = true;
    bool mapVisible = false;
    std::vector<SaveSlot> saves;
    std::vector<Item> items;
    std::vector<Item> shop;
    std::vector<MapMarker> mapMarkers;
    std::vector<MapFootprint> mapFootprints;
    std::array<std::string, static_cast<int>(Setting::Count)> settings;
};

class Ui {
public:
    Ui();
    ~Ui();
    Screen GetScreen() const { return screen_; }
    void SetScreen(Screen screen);
    bool IsModal() const { return screen_ != Screen::Playing; }
    bool CapturesPointer() const { return IsModal() || capturedPointer_; }
    void HideDocumentPreviews();
    void RestoreDocumentPreviews();
    Command Pointer(float x, float y, bool down, const View& view);
    Command Key(SDL_Keycode key, const View& view);
    void Scroll(float amount);
    void Draw(Renderer2D& renderer, int width, int height, const View& view);

private:
    enum class Target {
        None, Saves, Settings, Inventory, Growth, Shop, Back, Title, DeleteMode, PreviousPage,
        NextPage, ChooseSave, CancelDelete, ConfirmDelete, SendCommand
    };

    struct Button {
        float x;
        float y;
        float halfWidth;
        float halfHeight;
        float radius;
        Target target;
        Command command;
        float rotation = 0.0f;
        int layer = 0;
    };

    struct MenuDocuments;
    void RefreshMenuDocument();
    const UI::UiDocument* ActiveMenuDocument() const;
    void LayoutMenuDocument(const UI::UiDocument& document, Renderer2D* renderer, const View& view,
                            std::vector<Button>& buttons) const;
    void Layout(Renderer2D* renderer, const View& view, std::vector<Button>& buttons) const;
    void SyncSaveList(const View& view);
    Command Activate(const Button& button);
    Command Back();

    Screen screen_ = Screen::Title;
    Screen settingsReturn_ = Screen::Title;
    int width_ = 0;
    int height_ = 0;
    int savePage_ = 0;
    int deleteId_ = 0;
    bool deleteMode_ = false;
    bool confirmingDelete_ = false;
    bool wasDown_ = false;
    bool capturedPointer_ = false;
    float downX_ = 0.0f;
    float downY_ = 0.0f;
    float pointerY_ = 0.0f;
    float settingsScroll_ = 0.0f;
    Screen pointerScreen_ = Screen::Title;
    std::unique_ptr<MenuDocuments> menuDocuments_;
};

} // namespace ohos_prototype
