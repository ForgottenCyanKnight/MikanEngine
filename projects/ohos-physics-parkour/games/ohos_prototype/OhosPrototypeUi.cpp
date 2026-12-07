#include "OhosPrototypeUi.h"

#include "Core/ProjectManager.h"
#include "Rendering/Renderer2D.h"
#include "Rendering/TextRenderer.h"
#include "UI/Canvas2D.h"
#include "UI/UiDocument.h"

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string_view>

namespace ohos_prototype {
namespace {

constexpr int kBaseLayer = 120;
constexpr int kSavesPerPage = 3;
const glm::vec4 kWhite{0.96f, 0.98f, 1.0f, 1.0f};
const glm::vec4 kDimText{0.68f, 0.76f, 0.84f, 1.0f};
const glm::vec4 kGold{1.0f, 0.84f, 0.43f, 1.0f};
const glm::vec4 kButton{0.12f, 0.22f, 0.33f, 0.94f};
const glm::vec4 kHighlight{0.12f, 0.36f, 0.54f, 0.97f};
const glm::vec4 kDanger{0.52f, 0.15f, 0.16f, 0.97f};
const glm::vec4 kInactive{0.15f, 0.19f, 0.25f, 0.86f};
const glm::vec4 kPanel{0.07f, 0.105f, 0.16f, 0.96f};

glm::vec2 Rotate(glm::vec2 point, float radians)
{
    const float cosine = std::cos(radians);
    const float sine = std::sin(radians);
    return {cosine * point.x - sine * point.y, sine * point.x + cosine * point.y};
}

bool Hit(float x, float y, float centerX, float centerY, float halfWidth, float halfHeight, float radius,
         float rotation = 0.0f)
{
    glm::vec2 local{x - centerX, y - centerY};
    if (rotation != 0.0f) local = Rotate(local, -rotation);
    const float offsetX = std::abs(local.x);
    const float offsetY = std::abs(local.y);
    if (offsetX > halfWidth || offsetY > halfHeight) return false;
    const float cornerX = std::max(0.0f, offsetX - (halfWidth - radius));
    const float cornerY = std::max(0.0f, offsetY - (halfHeight - radius));
    return cornerX * cornerX + cornerY * cornerY <= radius * radius;
}

void Box(Renderer2D& renderer, float x, float y, float hw, float hh, float radius,
         const glm::vec4& color, int layer, float rotation = 0.0f)
{
    const glm::vec2 center{x, y};
    const auto transform = [&](glm::vec2 point) {
        return rotation == 0.0f ? point : center + Rotate(point - center, rotation);
    };
    const auto rectangle = [&](glm::vec2 topLeft, glm::vec2 size) {
        if (rotation == 0.0f) {
            renderer.DrawRect(topLeft, size, color, layer);
            return;
        }
        Quad2D quad{};
        quad.p0 = transform(topLeft);
        quad.p1 = transform(topLeft + glm::vec2(size.x, 0.0f));
        quad.p2 = transform(topLeft + size);
        quad.p3 = transform(topLeft + glm::vec2(0.0f, size.y));
        quad.uv0 = quad.uv1 = glm::vec2(0.5f);
        quad.color = color;
        quad.texture = renderer.GetWhiteTexture();
        quad.layer = layer;
        renderer.DrawQuad(quad);
    };
    if (radius <= 0.0f) {
        rectangle({x - hw, y - hh}, {2.0f * hw, 2.0f * hh});
        return;
    }
    if (radius == hw && radius == hh) {
        renderer.DrawCircle({x, y}, radius, color, layer, 36);
        return;
    }
    if (hw > radius) {
        rectangle({x - hw + radius, y - hh}, {2.0f * (hw - radius), 2.0f * hh});
    }
    if (hh > radius) {
        rectangle({x - hw, y - hh + radius}, {radius, 2.0f * (hh - radius)});
        rectangle({x + hw - radius, y - hh + radius}, {radius, 2.0f * (hh - radius)});
    }
    constexpr float quarter = 1.570796327f;
    constexpr int segments = 6;
    const std::array<glm::vec2, 4> centers{{
        {x + hw - radius, y + hh - radius}, {x - hw + radius, y + hh - radius},
        {x - hw + radius, y - hh + radius}, {x + hw - radius, y - hh + radius}
    }};
    for (int corner = 0; corner < 4; ++corner) {
        const glm::vec2 cornerCenter = centers[corner];
        for (int segment = 0; segment < segments; ++segment) {
            const float a = quarter * (corner + static_cast<float>(segment) / segments);
            const float b = quarter * (corner + static_cast<float>(segment + 1) / segments);
            Tri2D triangle{};
            triangle.p0 = transform(cornerCenter);
            triangle.p1 = transform(cornerCenter + radius * glm::vec2(std::cos(a), std::sin(a)));
            triangle.p2 = transform(cornerCenter + radius * glm::vec2(std::cos(b), std::sin(b)));
            triangle.uv0 = triangle.uv1 = triangle.uv2 = glm::vec2(0.5f);
            triangle.color = color;
            triangle.texture = renderer.GetWhiteTexture();
            triangle.layer = layer;
            renderer.DrawTriangle(triangle);
        }
    }
}

std::string SceneName(std::string_view scene)
{
    if (scene.find("forest_test") != std::string_view::npos) return "森林遗迹";
    if (scene.find("physics_parkour") != std::string_view::npos || scene.find("parkour") != std::string_view::npos) return "物理跑酷";
    if (scene.find("arena") != std::string_view::npos) return "竞技场";
    if (scene.find("workshop") != std::string_view::npos) return "工坊";
    if (scene.find("terrain_demo") != std::string_view::npos) return "地形演示";
    if (scene.find("main") != std::string_view::npos) return "主场景";
    return std::string(scene);
}

std::string Decimal(float value, int precision = 1)
{
    char number[48];
    std::snprintf(number, sizeof(number), "%.*f", precision, value);
    return number;
}

float MaxSettingsScroll(float width, float height)
{
    return std::max(0.0f, 1.13f * std::min(width, height) - 0.50f * height);
}

constexpr const char* kTitleDocument = "ui/ohos_title.ui.json";
constexpr const char* kSavesDocument = "ui/ohos_saves.ui.json";

void ReplaceToken(std::string& text, std::string_view token, std::string_view value)
{
    std::size_t position = 0;
    while ((position = text.find(token, position)) != std::string::npos) {
        text.replace(position, token.size(), value);
        position += value.size();
    }
}

void DrawMap(Renderer2D& renderer, const View& view, float scale)
{
    const glm::vec2 center(0.155f * scale, 0.17f * scale);
    const float half = 0.12f * scale;
    const float pixelsPerMeter = half / 24.0f;
    const auto faded = [&](glm::vec4 color) {
        color.a *= std::clamp(view.uiOpacity, 0.0f, 1.0f);
        return color;
    };
    const glm::vec4 frame = view.glassEnabled ? glm::vec4(0.10f, 0.20f, 0.27f, 0.60f)
                                              : glm::vec4(0.025f, 0.055f, 0.075f, 0.92f);
    Box(renderer, center.x, center.y, half, half, 0.015f * scale, faded(frame), kBaseLayer + 2);
    const glm::vec4 grid = faded({0.55f, 0.75f, 0.80f, 0.22f});
    for (int index = -2; index <= 2; ++index) {
        const float offset = static_cast<float>(index) * half * 0.5f;
        const float thickness = std::max(1.0f, 0.0014f * scale);
        renderer.DrawLine(center + glm::vec2(offset, -half), center + glm::vec2(offset, half), thickness, grid, kBaseLayer + 3);
        renderer.DrawLine(center + glm::vec2(-half, offset), center + glm::vec2(half, offset), thickness, grid, kBaseLayer + 3);
    }
    const glm::vec4 wall = faded({0.72f, 0.76f, 0.79f, 0.68f});
    for (const auto& footprint : view.mapFootprints) {
        const float x = footprint.x - view.mapPlayerX;
        const float z = footprint.z - view.mapPlayerZ;
        const float left = std::max(-24.0f, x - footprint.halfWidth);
        const float right = std::min(24.0f, x + footprint.halfWidth);
        const float top = std::max(-24.0f, z - footprint.halfDepth);
        const float bottom = std::min(24.0f, z + footprint.halfDepth);
        if (right <= left || bottom <= top) continue;
        renderer.DrawRect(center + pixelsPerMeter * glm::vec2(left, top),
                          pixelsPerMeter * glm::vec2(right - left, bottom - top), wall, kBaseLayer + 3);
    }
    constexpr int markerCount = 4;
    const std::array<glm::vec4, markerCount> colors{{
        {1.0f, 0.16f, 0.13f, 1.0f}, {0.18f, 1.0f, 0.35f, 1.0f},
        {0.18f, 0.45f, 1.0f, 1.0f}, {1.0f, 0.84f, 0.43f, 1.0f}
    }};
    for (const auto& marker : view.mapMarkers) {
        const auto color = faded(colors[static_cast<int>(marker.kind)]);
        const float radius = scale * (marker.kind == MapMarkerKind::Enemy ? 0.008f : 0.006f);
        const glm::vec2 delta = pixelsPerMeter * glm::vec2(marker.x - view.mapPlayerX, marker.z - view.mapPlayerZ);
        const float limit = half - radius - 0.003f * scale;
        const float clamped = std::max(1.0f, std::max(std::abs(delta.x), std::abs(delta.y)) / limit);
        renderer.DrawCircle(center + delta / clamped, radius, color, kBaseLayer + 4, 12);
    }
    const auto white = faded(kWhite);
    const float northY = center.y - half + 0.004f * scale;
    renderer.DrawLine({center.x - 0.016f * scale, northY}, {center.x + 0.016f * scale, northY},
                      0.004f * scale, white, kBaseLayer + 4);
    renderer.DrawCircle(center, 0.008f * scale, white, kBaseLayer + 4, 16);
    const auto heading = glm::vec2(std::sin(view.mapPlayerYaw), std::cos(view.mapPlayerYaw));
    renderer.DrawCircle(center + 0.017f * scale * heading, 0.0035f * scale, white, kBaseLayer + 4, 12);
}

} // namespace

struct Ui::MenuDocuments {
    struct File {
        std::string path;
        std::optional<std::filesystem::file_time_type> writeTime;
        std::optional<UI::UiDocument> document;
        std::chrono::steady_clock::time_point nextCheck{};
    };

    File title;
    File saves;
    std::vector<ECS::EntityHandle> hiddenPreviews;
};

Ui::Ui() : menuDocuments_(std::make_unique<MenuDocuments>()) {}
Ui::~Ui() = default;

void Ui::RefreshMenuDocument()
{
    if (wasDown_ || (screen_ != Screen::Title && screen_ != Screen::Saves)) return;
    const bool title = screen_ == Screen::Title;
    auto& file = title ? menuDocuments_->title : menuDocuments_->saves;
    const auto now = std::chrono::steady_clock::now();
    if (now < file.nextCheck) return;
    file.nextCheck = now + std::chrono::milliseconds(500);
    const auto path = ProjectManager::GetInstance().ResolveAssetPath(title ? kTitleDocument : kSavesDocument);
    if (file.path != path) {
        file.path = path;
        file.writeTime.reset();
        file.document.reset();
    }

    std::error_code error;
    const std::filesystem::path assetPath(std::u8string(path.begin(), path.end()));
    const auto writeTime = std::filesystem::last_write_time(assetPath, error);
    if (error) {
        file.writeTime.reset();
        file.document.reset();
        return;
    }
    if (file.writeTime == writeTime) return;
    file.writeTime = writeTime;
    UI::UiDocument updated;
    std::string details;
    if (UI::LoadUiDocument(path, updated, &details)) {
        file.document = std::move(updated);
    } else {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[OHOS Prototype] UI document %s: %s",
                    path.c_str(), details.c_str());
    }
}

void Ui::HideDocumentPreviews()
{
    auto& scene = ECS::SceneECS::GetInstance();
    auto& ecs = ECS::Coordinator::GetInstance();
    auto& hidden = menuDocuments_->hiddenPreviews;
    std::erase_if(hidden, [&ecs](ECS::EntityHandle entity) { return !ecs.IsAlive(entity); });
    for (const char* path : {kTitleDocument, kSavesDocument}) {
        const auto canvas = UI::FindUiDocumentByPath(path);
        if (canvas == ECS::INVALID_ENTITY) continue;
        auto pending = scene.GetChildren(canvas);
        while (!pending.empty()) {
            const auto entity = pending.back();
            pending.pop_back();
            const auto& children = scene.GetChildren(entity);
            pending.insert(pending.end(), children.begin(), children.end());
            const bool widget = ecs.HasComponent<ECS::Sprite2DComponent>(entity) ||
                ecs.HasComponent<ECS::TextComponent>(entity) || ecs.HasComponent<ECS::ButtonComponent>(entity) ||
                ecs.HasComponent<ECS::Slice9Component>(entity);
            if (!widget || !scene.IsVisible(entity)) continue;
            hidden.push_back(ecs.GetEntityHandle(entity));
            scene.SetVisible(entity, false);
        }
    }
}

void Ui::RestoreDocumentPreviews()
{
    auto& scene = ECS::SceneECS::GetInstance();
    auto& ecs = ECS::Coordinator::GetInstance();
    for (const auto handle : menuDocuments_->hiddenPreviews) {
        if (ecs.IsAlive(handle)) scene.SetVisible(handle.entity, true);
    }
    menuDocuments_->hiddenPreviews.clear();
}

const UI::UiDocument* Ui::ActiveMenuDocument() const
{
    if (screen_ == Screen::Title && menuDocuments_->title.document) return &*menuDocuments_->title.document;
    if (screen_ == Screen::Saves && menuDocuments_->saves.document) return &*menuDocuments_->saves.document;
    return nullptr;
}

void Ui::SetScreen(Screen screen)
{
    if (screen == Screen::Title) menuDocuments_->title.nextCheck = {};
    if (screen == Screen::Saves) menuDocuments_->saves.nextCheck = {};
    if (screen_ == screen) return;
    if (screen == Screen::Settings) {
        settingsReturn_ = screen_ == Screen::Title ? Screen::Title : Screen::Playing;
        settingsScroll_ = 0.0f;
    }
    if (screen == Screen::Saves) {
        savePage_ = 0;
        deleteMode_ = false;
        confirmingDelete_ = false;
    }
    screen_ = screen;
}

void Ui::SyncSaveList(const View& view)
{
    if (screen_ != Screen::Saves || view.savingOrLoading) return;
    if (confirmingDelete_) {
        const auto record = std::find_if(view.saves.begin(), view.saves.end(), [this](const SaveSlot& save) {
            return save.id == deleteId_;
        });
        if (record == view.saves.end()) confirmingDelete_ = false;
    }
    if (view.saves.empty()) deleteMode_ = false;
    const int lastPage = std::max(0, (static_cast<int>(view.saves.size()) - 1) / kSavesPerPage);
    savePage_ = std::min(savePage_, lastPage);
}

Command Ui::Back()
{
    switch (screen_) {
    case Screen::Saves:
        if (confirmingDelete_) {
            confirmingDelete_ = false;
        } else {
            SetScreen(Screen::Title);
        }
        break;
    case Screen::Settings: SetScreen(settingsReturn_); break;
    case Screen::Growth: SetScreen(Screen::Inventory); break;
    case Screen::Inventory:
    case Screen::Shop: SetScreen(Screen::Playing); break;
    case Screen::Playing: SetScreen(Screen::Settings); break;
    case Screen::Retry: return {Action::ReturnToTitle};
    case Screen::Title: break;
    }
    return {};
}

Command Ui::Activate(const Button& button)
{
    switch (button.target) {
    case Target::Saves: SetScreen(Screen::Saves); break;
    case Target::Settings: SetScreen(Screen::Settings); break;
    case Target::Inventory: SetScreen(Screen::Inventory); break;
    case Target::Growth: SetScreen(Screen::Growth); break;
    case Target::Shop: SetScreen(Screen::Shop); break;
    case Target::Back: return Back();
    case Target::Title:
        if (screen_ == Screen::Settings && settingsReturn_ == Screen::Title) {
            SetScreen(Screen::Title);
            break;
        }
        return {Action::ReturnToTitle};
    case Target::DeleteMode: deleteMode_ = !deleteMode_; break;
    case Target::PreviousPage: savePage_ = button.command.value; break;
    case Target::NextPage: savePage_ = button.command.value; break;
    case Target::ChooseSave:
        if (!deleteMode_) return {Action::LoadSave, button.command.value};
        deleteId_ = button.command.value;
        confirmingDelete_ = true;
        break;
    case Target::CancelDelete: confirmingDelete_ = false; break;
    case Target::ConfirmDelete: return {Action::DeleteSave, deleteId_};
    case Target::SendCommand: return button.command;
    case Target::None: break;
    }
    return {};
}

Command Ui::Pointer(float x, float y, bool down, const View& view)
{
    SyncSaveList(view);
    const bool pressed = down && !wasDown_;
    const bool released = !down && wasDown_;
    wasDown_ = down;
    const auto buttonAt = [&](float px, float py, std::vector<Button>& buttons) -> const Button* {
        Layout(nullptr, view, buttons);
        const auto match = std::find_if(buttons.begin(), buttons.end(), [&](const Button& button) {
            return Hit(px, py, button.x, button.y, button.halfWidth, button.halfHeight, button.radius, button.rotation);
        });
        return match == buttons.end() ? nullptr : &*match;
    };

    if (pressed) {
        downX_ = x;
        downY_ = pointerY_ = y;
        pointerScreen_ = screen_;
        std::vector<Button> buttons;
        capturedPointer_ = IsModal() || buttonAt(x, y, buttons) != nullptr;
    } else if (down && screen_ == Screen::Settings && pointerScreen_ == Screen::Settings) {
        if (downY_ >= 0.28f * height_ && downY_ <= 0.78f * height_) {
            settingsScroll_ = std::clamp(settingsScroll_ + pointerY_ - y, 0.0f,
                                         MaxSettingsScroll(static_cast<float>(width_), static_cast<float>(height_)));
        }
        pointerY_ = y;
    } else if (released && capturedPointer_ && pointerScreen_ == screen_) {
        const float tapRadius = std::max(4.0f, 0.014f * std::min(width_, height_));
        if (std::hypot(x - downX_, y - downY_) <= tapRadius) {
            std::vector<Button> buttons;
            if (const Button* button = buttonAt(downX_, downY_, buttons)) return Activate(*button);
        }
    } else if (!down && !released) {
        capturedPointer_ = false;
    }
    return {};
}

Command Ui::Key(SDL_Keycode key, const View& view)
{
    SyncSaveList(view);
    if (screen_ == Screen::Saves && view.savingOrLoading) return {};
    if (key == SDLK_ESCAPE) return Back();
    switch (screen_) {
    case Screen::Title:
        if (key == SDLK_RETURN || key == SDLK_SPACE) SetScreen(Screen::Saves);
        break;
    case Screen::Saves:
        if (confirmingDelete_) {
            if (key == SDLK_RETURN) return {Action::DeleteSave, deleteId_};
        } else if (key == SDLK_RETURN && !deleteMode_) {
            return {Action::NewGame};
        }
        break;
    case Screen::Playing:
        if (key == SDLK_B) SetScreen(Screen::Inventory);
        if (key == SDLK_TAB) SetScreen(Screen::Shop);
        if (key == SDLK_E) {
            if (view.nearSave) return {Action::SaveAtPoint};
            if (view.chestAvailable) return {Action::OpenChest};
            return {Action::Interact};
        }
        if (key == SDLK_P && view.potions > 0) return {Action::UsePotion};
        if (key == SDLK_1 && view.swordAvailable) return {Action::ToggleSword};
        if (key == SDLK_2 && view.pistolAvailable) return {Action::TogglePistol};
        if (key == SDLK_R && view.pistolEquipped) return {Action::Reload};
        break;
    case Screen::Inventory:
        if (key == SDLK_B) return Back();
        break;
    case Screen::Shop:
        if (key == SDLK_TAB) return Back();
        break;
    case Screen::Retry:
        if (key == SDLK_RETURN || key == SDLK_SPACE) return {Action::Retry};
        break;
    case Screen::Settings:
    case Screen::Growth: break;
    }
    return {};
}

void Ui::Scroll(float amount)
{
    if (screen_ != Screen::Settings) return;
    settingsScroll_ = std::clamp(settingsScroll_ - amount * 0.07f * std::min(width_, height_), 0.0f,
                                 MaxSettingsScroll(static_cast<float>(width_), static_cast<float>(height_)));
}

void Ui::Draw(Renderer2D& renderer, int width, int height, const View& view)
{
    width_ = width;
    height_ = height;
    SyncSaveList(view);
    RefreshMenuDocument();
    std::vector<Button> buttons;
    Layout(&renderer, view, buttons);
}

void Ui::LayoutMenuDocument(const UI::UiDocument& document, Renderer2D* renderer, const View& view,
                            std::vector<Button>& buttons) const
{
    struct RowNodes { std::string_view button, title, date; };
    constexpr RowNodes rows[] = {
        {"saves.row.0", "saves.row.0.title", "saves.row.0.date"},
        {"saves.row.1", "saves.row.1.title", "saves.row.1.date"},
        {"saves.row.2", "saves.row.2.title", "saves.row.2.date"}
    };
    static_assert(std::size(rows) == kSavesPerPage);
    constexpr std::pair<std::string_view, Target> targets[] = {
        {"title.start", Target::Saves}, {"title.settings", Target::Settings},
        {"saves.back", Target::Back}, {"saves.deleteMode", Target::DeleteMode},
        {"saves.previous", Target::PreviousPage}, {"saves.next", Target::NextPage},
        {"saves.choose", Target::ChooseSave}, {"saves.new", Target::SendCommand},
        {"confirm.cancel", Target::CancelDelete}, {"confirm.delete", Target::ConfirmDelete}
    };
    const glm::vec2 viewport(static_cast<float>(width_), static_cast<float>(height_));
    const glm::vec2 layoutSize = document.canvas.stretchToViewport
        ? viewport : glm::vec2(document.canvas.width, document.canvas.height);
    const float fontScale = std::min(layoutSize.x, layoutSize.y)
        / std::min(document.canvas.width, document.canvas.height);
    const bool onSaves = screen_ == Screen::Saves;
    const int saveCount = static_cast<int>(view.saves.size());
    const int pageCount = std::max(1, (saveCount + kSavesPerPage - 1) / kSavesPerPage);
    const int page = std::clamp(savePage_, 0, pageCount - 1);

    const auto drawText = [](const ECS::TextComponent& text, const std::string& value,
                             glm::vec2 position, float fontSize) {
        if (value.empty() || fontSize <= 0.0f) return;
        auto& font = TextRenderer::GetInstance();
        if (!font.IsReady()) return;
        switch (text.renderMode) {
        case ECS::TextComponent::RenderMode::Bitmap:
            font.DrawString(value, position.x, position.y, fontSize, text.color, text.layer);
            break;
        case ECS::TextComponent::RenderMode::Sdf:
            font.DrawStringSdf(value, position.x, position.y, fontSize, text.color, text.layer);
            break;
        case ECS::TextComponent::RenderMode::Msdf:
            font.DrawStringMsdf(value, position.x, position.y, fontSize, text.color, text.layer);
            break;
        }
    };

    for (const auto& node : document.nodes) {
        const std::string_view id = node.id;
        const bool confirmationNode = id.starts_with("confirm.");
        if (onSaves && id != "saves.dim" && confirmationNode != confirmingDelete_) continue;

        bool visible = node.visible;
        bool enabled = !onSaves || !view.savingOrLoading;
        Command command;
        const SaveSlot* save = nullptr;
        if (onSaves) {
            for (int row = 0; row < kSavesPerPage; ++row) {
                if (id != rows[row].button && id != rows[row].title && id != rows[row].date) continue;
                const int index = page * kSavesPerPage + row;
                visible = visible && index < saveCount;
                if (visible) save = &view.saves[index];
                break;
            }
            if (confirmationNode) visible = true;
            if (id == "saves.deleteHint" || id == "saves.deleteDone") visible = deleteMode_;
            if (id == "saves.delete") visible = visible && !deleteMode_;
            if (id == "saves.delete" || id == "saves.deleteDone") enabled = enabled && saveCount > 0;
            if (id == "saves.empty") visible = saveCount == 0;
            if (id == "saves.new") visible = visible && !deleteMode_;
            if (id == "saves.previous") visible = visible && page > 0;
            if (id == "saves.next") visible = visible && page + 1 < pageCount;
            if (id == "saves.busy") visible = view.savingOrLoading;
            if (id == "saves.message" || id == "confirm.message") visible = !view.message.empty();
        }
        if (!visible) continue;

        if (node.sprite) {
            const auto& sprite = *node.sprite;
            const glm::vec2 baseSize(sprite.width, sprite.height);
            glm::vec2 position, size;
            UI::Canvas2D::ComputeAnchorLayout(layoutSize, sprite.anchorMin, sprite.anchorMax,
                                              node.position, baseSize, position, size);
            size *= node.scale;
            if (size.x <= 0.0f || size.y <= 0.0f) continue;
            const auto center = position + size * 0.5f;
            const float rotation = glm::radians(node.rotation);
            const bool button = sprite.type == ECS::Sprite2DComponent::Type::Button;
            const float radius = button ? std::min({size.x * 0.5f, size.y * 0.5f, size.y * 0.16f}) : 0.0f;

            if (enabled && button) {
                const auto entry = std::find_if(std::begin(targets), std::end(targets), [&](const auto& action) {
                    return node.action == action.first;
                });
                if (entry != std::end(targets)) {
                    auto target = entry->second;
                    if (target == Target::ChooseSave) {
                        if (save) command = {Action::LoadSave, save->id};
                        else target = Target::None;
                    }
                    if (target == Target::PreviousPage) command.value = std::max(0, page - 1);
                    if (target == Target::NextPage) command.value = std::min(pageCount - 1, page + 1);
                    if (target == Target::SendCommand) command = {Action::NewGame};
                    if (target != Target::None) {
                        buttons.push_back({center.x, center.y, size.x * 0.5f, size.y * 0.5f, radius,
                                           target, command, rotation, sprite.layer});
                    }
                }
            }
            if (!renderer) continue;
            Box(*renderer, center.x, center.y, size.x * 0.5f, size.y * 0.5f, radius, sprite.color, sprite.layer, rotation);
            auto& font = TextRenderer::GetInstance();
            if (button && !sprite.label.empty() && font.IsReady()) {
                const float fontSize = sprite.labelFontSize > 0.0f ? sprite.labelFontSize * fontScale : size.y * 0.3f;
                const float left = center.x - 0.5f * font.MeasureString(sprite.label, fontSize);
                font.DrawStringMsdf(sprite.label, left, center.y + fontSize * 0.31f, fontSize,
                                    enabled ? sprite.labelColor : kDimText, sprite.layer + 1);
            }
            continue;
        }

        if (!renderer || !node.text) continue;
        const auto& text = *node.text;
        auto value = text.text;
        if (save) {
            ReplaceToken(value, "{id}", std::to_string(save->id));
            ReplaceToken(value, "{scene}", SceneName(save->scene));
            ReplaceToken(value, "{date}", save->date);
        }
        if (id == "saves.page") {
            ReplaceToken(value, "{page}", std::to_string(page + 1));
            ReplaceToken(value, "{pages}", std::to_string(pageCount));
        }
        if (id == "confirm.prompt") ReplaceToken(value, "{id}", std::to_string(deleteId_));
        if (id == "saves.message" || id == "confirm.message") ReplaceToken(value, "{message}", view.message);

        auto& font = TextRenderer::GetInstance();
        const float fontSize = text.fontSize * node.scale.x * fontScale;
        if (!font.IsReady() || fontSize <= 0.0f) continue;
        const float height = text.renderMode == ECS::TextComponent::RenderMode::Bitmap
            ? font.GetLineHeight(fontSize) : font.GetSdfLineHeight(fontSize);
        glm::vec2 position, resolvedSize;
        const auto baselineOffset = glm::vec2(0.0f, (fontSize - text.fontSize) * 0.31f);
        UI::Canvas2D::ComputeAnchorLayout(layoutSize, text.anchorMin, text.anchorMax, node.position + baselineOffset,
                                          glm::vec2(font.MeasureString(value, fontSize), height > 0.0f ? height : fontSize),
                                          position, resolvedSize, text.pivot);
        drawText(text, value, position, fontSize);
    }

    std::reverse(buttons.begin(), buttons.end());
    std::stable_sort(buttons.begin(), buttons.end(), [](const Button& left, const Button& right) {
        return left.layer > right.layer;
    });
}

void Ui::Layout(Renderer2D* renderer, const View& view, std::vector<Button>& buttons) const
{
    if (width_ <= 0 || height_ <= 0) return;
    if (const auto* document = ActiveMenuDocument()) {
        LayoutMenuDocument(*document, renderer, view, buttons);
        return;
    }
    const float w = static_cast<float>(width_);
    const float h = static_cast<float>(height_);
    const float m = std::min(w, h);
    const float cx = 0.5f * w;
    const float panelWidth = std::min(0.88f * w, 1.65f * m);
    const auto box = [&](float x, float y, float hw, float hh, float radius, const glm::vec4& color, int layer = kBaseLayer + 2) {
        if (renderer) Box(*renderer, x, y, hw, hh, std::min({radius, hw, hh}), color, layer);
    };
    const auto label = [&](const std::string& text, float x, float y, float size, const glm::vec4& color = kWhite,
                           bool centered = true, int layer = kBaseLayer + 4) {
        if (!renderer || text.empty()) return;
        auto& font = TextRenderer::GetInstance();
        if (!font.IsReady()) return;
        const float left = centered ? x - 0.5f * font.MeasureString(text, size) : x;
        font.DrawStringMsdf(text, left, y + 0.31f * size, size, color, layer);
    };
    const auto button = [&](float x, float y, float hw, float hh, float radius, const std::string& title,
                            float size, Target target, Command command = {}, const glm::vec4& color = kButton) {
        if (target != Target::None) buttons.push_back({x, y, hw, hh, std::min({radius, hw, hh}), target, command});
        box(x, y, hw, hh, radius, color, kBaseLayer + 3);
        label(title, x, y, size, target == Target::None ? kDimText : kWhite);
    };
    const auto dim = [&](float alpha) { box(cx, 0.5f * h, cx, 0.5f * h, 0.0f, {0.01f, 0.02f, 0.04f, alpha}, kBaseLayer); };
    const glm::vec4 panelColor = view.glassEnabled ? glm::vec4(0.08f, 0.13f, 0.19f, 0.84f) : kPanel;
    const auto panel = [&] {
        dim(0.60f);
        box(cx, 0.51f * h, 0.5f * panelWidth, 0.42f * h, 0.023f * m, panelColor);
        button(cx + 0.45f * panelWidth, 0.145f * h, 0.036f * m, 0.032f * m,
               0.011f * m, "×", 0.039f * m, Target::Back);
    };

    switch (screen_) {
    case Screen::Title:
        label("MikanEngine", cx, 0.20f * h, 0.105f * m);
        label("基于自研游戏引擎的鸿蒙系统客户端实例", cx, 0.30f * h, 0.029f * m);
        button(cx, 0.60f * h, 0.24f * m, 0.072f * m, 0.022f * m,
               "开始游戏", 0.047f * m, Target::Saves, {}, kHighlight);
        button(cx, 0.83f * h, 0.24f * m, 0.062f * m, 0.022f * m,
               "设置", 0.040f * m, Target::Settings);
        break;

    case Screen::Saves: {
        dim(0.30f);
        const auto enabled = [&](Target target) { return view.savingOrLoading ? Target::None : target; };
        if (confirmingDelete_) {
            label("删除存档", cx, 0.12f * h, 0.054f * m);
            label("确认删除存档 " + std::to_string(deleteId_) + "？", cx, 0.40f * h, 0.038f * m);
            label("删除后无法恢复", cx, 0.50f * h, 0.028f * m, kDimText);
            button(cx, 0.83f * h, 0.24f * m, 0.052f * m, 0.017f * m,
                   "确认删除", 0.029f * m, enabled(Target::ConfirmDelete), {}, kDanger);
            button(0.12f * m, 0.09f * m, 0.08f * m, 0.035f * m, 0.011f * m,
                   "取消", 0.026f * m, enabled(Target::CancelDelete));
            label(view.message, cx, 0.72f * h, 0.025f * m, kGold);
            break;
        }
        const int pageCount = std::max(1, (static_cast<int>(view.saves.size()) + kSavesPerPage - 1) / kSavesPerPage);
        const int page = std::clamp(savePage_, 0, pageCount - 1);
        label("选择存档", cx, 0.12f * h, 0.054f * m);
        if (deleteMode_) label("点击要删除的存档", cx, 0.20f * h, 0.027f * m);
        button(0.12f * m, 0.09f * m, 0.08f * m, 0.035f * m, 0.011f * m,
               "返回", 0.027f * m, enabled(Target::Back));
        button(w - 0.12f * m, 0.09f * m, 0.08f * m, 0.035f * m, 0.011f * m,
               deleteMode_ ? "完成" : "删除", 0.027f * m,
               view.saves.empty() ? Target::None : enabled(Target::DeleteMode), {}, deleteMode_ ? kDanger : kButton);
        if (view.saves.empty()) label("没有存档请创建新游戏", cx, 0.43f * h, 0.035f * m, kDimText);
        const int first = page * kSavesPerPage;
        for (int row = 0; row < kSavesPerPage && first + row < static_cast<int>(view.saves.size()); ++row) {
            const auto& save = view.saves[first + row];
            const float y = (0.31f + 0.16f * row) * h;
            button(cx, y, 0.48f * m, 0.065f * m, 0.016f * m, "", 0.0f,
                   enabled(Target::ChooseSave), {Action::LoadSave, save.id});
            label("存档 " + std::to_string(save.id) + "  " + SceneName(save.scene), cx, y - 0.026f * m, 0.029f * m);
            label("最后保存 " + save.date, cx, y + 0.029f * m, 0.024f * m, kDimText);
        }
        if (!deleteMode_) {
            button(cx, 0.83f * h, 0.24f * m, 0.052f * m, 0.017f * m,
                   "创建新游戏", 0.028f * m, enabled(Target::SendCommand), {Action::NewGame}, kHighlight);
        }
        if (page > 0) {
            button(cx - 0.35f * m, 0.83f * h, 0.07f * m, 0.042f * m, 0.012f * m,
                   "上页", 0.027f * m, enabled(Target::PreviousPage), {Action::None, page - 1});
        }
        if (page + 1 < pageCount) {
            button(cx + 0.35f * m, 0.83f * h, 0.07f * m, 0.042f * m, 0.012f * m,
                   "下页", 0.027f * m, enabled(Target::NextPage), {Action::None, page + 1});
        }
        label(std::to_string(page + 1) + " / " + std::to_string(pageCount), cx, 0.94f * h, 0.023f * m, kDimText);
        if (view.savingOrLoading) label("正在处理存档…", cx, 0.72f * h, 0.029f * m);
        if (!view.message.empty()) label(view.message, cx, 0.725f * h, 0.028f * m, kGold);
        break;
    }

    case Screen::Settings: {
        dim(0.38f);
        box(cx, 0.5f * h + 0.0125f * m, 0.445f * m, 0.4025f * m, 0.024f * m, {0.68f, 0.82f, 0.94f, 0.70f}, kBaseLayer + 1);
        box(cx, 0.5f * h + 0.0125f * m, 0.442f * m, 0.3995f * m, 0.022f * m, panelColor);
        label("设置", cx - 0.36f * m, 0.19f * h, 0.053f * m, kWhite, false);
        button(cx + 0.39f * m, 0.19f * h, 0.042f * m, 0.042f * m, 0.012f * m,
               "×", 0.045f * m, Target::Back);
        struct SettingRow { const char* name; Setting setting; };
        constexpr SettingRow rows[] = {
            {"调试面板", Setting::Fps}, {"视角灵敏度", Setting::Sensitivity}, {"泛光", Setting::Bloom},
            {"渲染分辨率", Setting::RenderScale}, {"UI 透明度", Setting::UiOpacity}, {"阴影质量", Setting::ShadowQuality},
            {"液态玻璃", Setting::Glass}, {"抗锯齿 (FXAA)", Setting::Fxaa},
            {"实验：HTML 小游戏", Setting::Count}, {"线框调试", Setting::Wireframe}
        };
        const float top = 0.28f * h;
        const float bottom = 0.78f * h;
        const float maxScroll = MaxSettingsScroll(w, h);
        const float scroll = std::clamp(settingsScroll_, 0.0f, maxScroll);
        for (int row = 0; row < static_cast<int>(std::size(rows)); ++row) {
            const float y = top + 0.045f * m + row * 0.105f * m - scroll;
            if (y - 0.035f * m < top || y + 0.035f * m > bottom) continue;
            box(cx, y, 0.405f * m, 0.044f * m, 0.010f * m, kInactive);
            label(rows[row].name, cx - 0.36f * m, y, 0.028f * m, kWhite, false);
            if (rows[row].setting == Setting::Count) {
                button(cx + 0.23f * m, y, 0.13f * m, 0.035f * m, 0.009f * m,
                       "打开", 0.029f * m, Target::SendCommand, {Action::OpenMinigames});
                continue;
            }
            const int setting = static_cast<int>(rows[row].setting);
            button(cx + 0.23f * m, y, 0.13f * m, 0.035f * m, 0.009f * m,
                   view.settings[setting].empty() ? "切换" : view.settings[setting], 0.027f * m,
                   Target::SendCommand, {Action::AdjustSetting, setting, 1});
        }
        if (maxScroll > 0.0f) {
            const float trackHeight = bottom - top;
            const float thumbHalfHeight = 0.5f * trackHeight * trackHeight / (trackHeight + maxScroll);
            const float y = top + thumbHalfHeight + (bottom - top - 2.0f * thumbHalfHeight) * scroll / maxScroll;
            box(cx + 0.424f * m, 0.5f * (top + bottom), 0.0015f * m, 0.5f * trackHeight, 0.0f, kInactive);
            box(cx + 0.424f * m, y, 0.002f * m, thumbHalfHeight, 0.002f * m, kWhite, kBaseLayer + 3);
        }
        button(cx, 0.86f * h, 0.30f * m, 0.040f * m, 0.014f * m,
               "返回主菜单", 0.028f * m, Target::Title);
        if (!view.message.empty()) label(view.message, cx, 0.94f * h, 0.028f * m, kGold);
        break;
    }

    case Screen::Inventory: {
        panel();
        label("背包", cx, 0.145f * h, 0.055f * m);
        button(cx - 0.35f * panelWidth, 0.145f * h, 0.112f * m, 0.034f * m, 0.012f * m,
               "角色加点", 0.026f * m, Target::Growth);
        constexpr const char* slots[] = {"远程", "头盔", "护甲", "近战"};
        for (int slot = 0; slot < static_cast<int>(std::size(slots)); ++slot) {
            const float x = cx + (slot - 1.5f) * 0.245f * panelWidth;
            label(slots[slot], x, 0.211f * h, 0.032f * m, kDimText);
            const auto gear = std::find_if(view.items.begin(), view.items.end(), [slot](const Item& item) {
                return item.equipped && item.slot == slot;
            });
            const bool equipped = gear != view.items.end();
            button(x, 0.29f * h, 0.115f * panelWidth, 0.052f * h, 0.012f * m,
                   "", 0.0f, equipped ? Target::SendCommand : Target::None,
                   {Action::UnequipItem, equipped ? gear->id : -1}, equipped ? kHighlight : kInactive);
            label(equipped ? gear->name : "空", x, 0.275f * h, 0.027f * m);
            label(equipped ? gear->description : "未装备", x, 0.313f * h, 0.017f * m, kDimText);
        }
        label("轻点物品装备 轻点装备栏卸下", cx, 0.375f * h, 0.023f * m, kDimText);
        const float gridHalfWidth = 0.080f * panelWidth;
        const float slotFont = std::min(0.030f * m, 0.022f * panelWidth);
        std::array<const Item*, 15> bag{};
        for (const auto& item : view.items) {
            if (!item.equipped && item.cell >= 0 && item.cell < static_cast<int>(bag.size())) bag[item.cell] = &item;
        }
        for (const auto& item : view.items) {
            if (item.equipped || item.cell >= 0) continue;
            const auto next = std::find(bag.begin(), bag.end(), nullptr);
            if (next != bag.end()) *next = &item;
        }
        for (int cell = 0; cell < static_cast<int>(bag.size()); ++cell) {
            const float x = cx + (cell % 5 - 2) * 0.18f * panelWidth;
            const float y = (0.46f + 0.11f * (cell / 5)) * h;
            const Item* item = bag[cell];
            const Target target = item && item->slot >= 0 && item->slot < static_cast<int>(std::size(slots))
                ? Target::SendCommand : Target::None;
            button(x, y, gridHalfWidth, 0.044f * h, 0.010f * m, "", 0.0f, target,
                   {Action::EquipItem, item ? item->id : -1}, item ? kButton : kInactive);
            if (item) {
                label(item->name, x, y - (item->count > 1 ? 0.014f * m : 0.0f), slotFont);
                if (item->count > 1) label("×" + std::to_string(item->count), x, y + 0.021f * m, 0.022f * m, kDimText);
            }
        }
        label("攻击×" + Decimal(view.attackMultiplier, 2) + "    防御×" + Decimal(view.defenseMultiplier, 2)
              + "    移速×" + Decimal(view.speedMultiplier, 2), cx, 0.80f * h, 0.028f * m, kGold);
        label(view.message.empty() ? "药水已绑定快捷栏 恢复30血量" : view.message, cx, 0.865f * h, 0.023f * m, kDimText);
        break;
    }

    case Screen::Growth: {
        panel();
        label("角色加点", cx, 0.145f * h, 0.054f * m);
        button(cx - 0.35f * panelWidth, 0.145f * h, 0.112f * m, 0.034f * m, 0.012f * m,
               "返回背包", 0.026f * m, Target::Back);
        label("等级 " + std::to_string(view.level) + "    经验 " + std::to_string(view.xp) + " / "
              + std::to_string(view.xpRequired) + "    可用属性点 " + std::to_string(view.points), cx, 0.237f * h, 0.031f * m, kGold);
        const int points[] = {view.strength, view.defense, view.agility};
        constexpr const char* names[] = {"力量  攻击", "防御  减伤", "敏捷  移速"};
        constexpr int multipliers[] = {5, 5, 2};
        for (int index = 0; index < 3; ++index) {
            const float y = (0.36f + 0.14f * index) * h;
            label(std::string(names[index]) + "  " + std::to_string(points[index]) + "  (+"
                  + std::to_string(points[index] * multipliers[index]) + "%)", cx - 0.18f * m, y, 0.028f * m);
            button(cx + 0.25f * m, y, 0.12f * m, 0.042f * m, 0.012f * m, view.points > 0 ? "+1" : "无点数", 0.027f * m,
                   view.points > 0 ? Target::SendCommand : Target::None, {Action::SpendPoint, index},
                   view.points > 0 ? kHighlight : kInactive);
        }
        label("每次升级获得3点 分配后在存档点保存", cx, 0.86f * h, 0.025f * m, kDimText);
        break;
    }

    case Screen::Shop: {
        panel();
        label("商店", cx, 0.145f * h, 0.055f * m);
        label("金币 " + std::to_string(view.gold), cx - 0.30f * panelWidth, 0.145f * h, 0.030f * m, kGold);
        const float column = cx - 0.28f * panelWidth;
        for (int row = 0; row < std::min(5, static_cast<int>(view.shop.size())); ++row) {
            const auto& item = view.shop[row];
            const float y = (0.275f + 0.105f * row) * h;
            label(item.name, column, y - 0.016f * m, 0.028f * m);
            label(item.description, column, y + 0.018f * m, 0.018f * m, kDimText);
            const bool affordable = view.gold >= item.price;
            button(cx + 0.28f * panelWidth, y, 0.14f * panelWidth, 0.048f * h, 0.012f * m,
                   "购买 " + std::to_string(item.price), 0.024f * m, Target::SendCommand, {Action::BuyItem, row},
                   affordable ? kHighlight : kInactive);
        }
        label(view.message.empty() ? "击杀敌人获得金币 装备请到背包中穿戴" : view.message, cx, 0.80f * h, 0.022f * m, kGold);
        break;
    }

    case Screen::Retry:
        dim(0.72f);
        label("你死了", cx, 0.36f * h, 0.085f * m);
        button(cx, 0.62f * h, 0.22f * m, 0.072f * m, 0.021f * m,
               "重试", 0.051f * m, Target::SendCommand, {Action::Retry}, kDanger);
        button(0.95f * w, 0.085f * h, 0.04f * m, 0.04f * m, 0.011f * m,
               "菜单", 0.026f * m, Target::Title);
        break;

    case Screen::Playing: {
        const float opacity = std::clamp(view.uiOpacity, 0.0f, 1.0f);
        const auto hudColor = [opacity](glm::vec4 color) { color.a *= opacity; return color; };
        const auto radial = [&](float x, float y, float r, const std::string& title, Target target,
                                Command command = {}, const glm::vec4& color = kButton) {
            button(x, y, r, r, r, title, 0.031f * m, target, command, hudColor(color));
        };
        const float barY = h - 0.085f * m;
        box(cx, barY, 0.185f * m, 0.064f * m, 0.025f * m, hudColor({0.07f, 0.12f, 0.19f, 0.72f}));
        radial(cx + 0.12f * m, barY, 0.048f * m, "", Target::SendCommand,
               {Action::UsePotion}, {0.48f, 0.16f, 0.22f, 0.92f});
        label("药水×" + std::to_string(view.potions), cx + 0.12f * m, barY, 0.018f * m, hudColor(kWhite));
        if (view.hitFlash > 0.0f) {
            box(cx, 0.5f * h, cx, 0.5f * h, 0.0f, hudColor({0.92f, 0.05f, 0.03f, 0.28f * view.hitFlash}), kBaseLayer + 1);
        }
        if (view.nearSave || view.chestAvailable) {
            const bool save = view.nearSave;
            button(cx, h - 0.36f * m, 0.14f * m, 0.055f * m, 0.019f * m, save ? "保存" : "开启宝箱",
                   0.037f * m, Target::SendCommand, {save ? Action::SaveAtPoint : Action::OpenChest}, hudColor(kHighlight));
        }
        if (view.swordAvailable) {
            radial(cx - 0.12f * m, barY, 0.048f * m, "剑", Target::SendCommand, {Action::ToggleSword},
                   view.swordDrawn ? kHighlight : kButton);
        }
        if (view.pistolAvailable) {
            radial(cx, barY, 0.048f * m, "手枪", Target::SendCommand, {Action::TogglePistol},
                   view.pistolEquipped ? kHighlight : kButton);
        }
        radial(w - 0.075f * m, 0.085f * m, 0.055f * m, "设置", Target::Settings);
        radial(w - 0.225f * m, 0.085f * m, 0.055f * m, "背包", Target::Inventory);
        radial(w - 0.375f * m, 0.085f * m, 0.055f * m, "商店", Target::Shop, {}, {0.55f, 0.42f, 0.12f, 0.78f});
        if (view.pistolEquipped) {
            const float y = h - 0.61f * m;
            radial(w - 0.50f * m, y, 0.052f * m, "瞄准", Target::SendCommand, {Action::Aim}, view.aiming ? kHighlight : kButton);
            radial(w - 0.32f * m, y, 0.052f * m, "射击", Target::SendCommand, {Action::Attack});
            radial(w - 0.14f * m, y, 0.052f * m, "换弹", Target::SendCommand, {Action::Reload});
            const std::string ammo = view.pistolReloading ? "换弹中" : "弹量 " + std::to_string(view.ammo) + "/"
                + std::to_string(view.ammoCapacity) + "  备弹 " + std::to_string(view.reserve);
            label(ammo, cx, h - 0.185f * m, 0.026f * m);
            if (view.aiming && renderer) {
                renderer->DrawLine({cx - 0.018f * m, 0.5f * h}, {cx + 0.018f * m, 0.5f * h}, 1.5f, kWhite, kBaseLayer + 4);
                renderer->DrawLine({cx, 0.5f * h - 0.018f * m}, {cx, 0.5f * h + 0.018f * m}, 1.5f, kWhite, kBaseLayer + 4);
            }
        }
        const float attackX = w - 0.17f * m;
        const float attackY = h - 0.16f * m;
        radial(attackX, attackY, 0.09f * m, "攻击", Target::SendCommand, {Action::Attack}, {0.34f, 0.17f, 0.18f, 0.83f});
        constexpr float radians = 0.017453293f;
        constexpr float angles[] = {-90.0f, -140.0f, -190.0f};
        constexpr const char* controls[] = {"跳跃", "冲刺", "蹲伏"};
        constexpr Action actions[] = {Action::Jump, Action::Sprint, Action::Crouch};
        for (int i = 0; i < 3; ++i) {
            const float angle = angles[i] * radians;
            radial(attackX + 0.22f * m * std::cos(angle), attackY + 0.22f * m * std::sin(angle),
                   0.055f * m, controls[i], Target::SendCommand, {actions[i]});
        }
        if (!renderer) break;
        if (view.mapVisible) DrawMap(*renderer, view, m);

        const float hp = std::clamp(view.hp / std::max(1.0f, view.maxHp), 0.0f, 1.0f);
        const float healthX = (view.mapVisible ? 0.46f : 0.19f) * m;
        box(healthX, 0.085f * m, 0.145f * m, 0.018f * m, 0.012f * m, hudColor({0.035f, 0.045f, 0.06f, 0.86f}));
        if (hp > 0.0f) {
            const glm::vec4 fill = hp > 0.50f ? glm::vec4(0.20f, 0.82f, 0.32f, 0.94f)
                : hp > 0.25f ? glm::vec4(0.96f, 0.64f, 0.16f, 0.94f) : glm::vec4(0.92f, 0.18f, 0.18f, 0.94f);
            const float half = 0.141f * m * hp;
            box(healthX - 0.141f * m + half, 0.085f * m, half, 0.014f * m, 0.009f * m, hudColor(fill), kBaseLayer + 3);
        }
        label("血量 " + Decimal(view.hp, 0), healthX, 0.085f * m, 0.027f * m);
        label("Lv. " + std::to_string(view.level) + "  EXP " + std::to_string(view.xp) + "/"
              + std::to_string(view.xpRequired) + "  +" + std::to_string(view.points), healthX, 0.129f * m, 0.020f * m);
        label("金币 " + std::to_string(view.gold), healthX, 0.166f * m, 0.024f * m, kGold);
        if (view.fps > 0) label(std::to_string(view.fps) + " FPS", 0.045f * m, (view.mapVisible ? 0.325f : 0.206f) * m,
                                0.027f * m, kDimText, false);
        if (view.checkpointCount > 0) {
            std::string parkour = view.courseFinished ? "完成跑酷" : "跑酷";
            parkour += "   检查点 " + std::to_string(view.checkpoint) + " / " + std::to_string(view.checkpointCount);
            parkour += "    " + Decimal(view.seconds, 2) + " 秒    坠落 " + std::to_string(view.falls);
            label(parkour, cx, 0.15f * m, 0.025f * m, kGold);
        } else if (view.waveCount > 0) {
            label("竞技场   第 " + std::to_string(view.wave) + " / " + std::to_string(view.waveCount) + " 波    剩余 "
                  + std::to_string(view.enemiesRemaining), cx, 0.15f * m, 0.029f * m);
        } else {
            label(view.sceneTitle, cx, 0.15f * m, 0.028f * m, kDimText);
        }
        if (!view.objective.empty()) {
            box(cx, 0.095f * m, 0.30f * m, 0.027f * m, 0.012f * m, hudColor({0.06f, 0.24f, 0.29f, 0.85f}));
            label(view.objective, cx, 0.095f * m, 0.022f * m);
        }
        label(view.message, cx, 0.77f * h, 0.033f * m, kGold);
        break;
    }
    }
}

} // namespace ohos_prototype
