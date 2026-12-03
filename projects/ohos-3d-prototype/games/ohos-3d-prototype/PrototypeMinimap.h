#pragma once
#include "ECS/Types.h"
#include "json.hpp"
#include "ui_source/minimap_ui.h"
#include <string>
#include <vector>

namespace OhosStudy {
// Native scene adapter for the original CPU minimap. Terrain samples are built
// once per area; frame updates touch only existing moving cube footprints.
class PrototypeMinimap {
public:
    PrototypeMinimap()=default;
    PrototypeMinimap(const PrototypeMinimap&)=delete;
    PrototypeMinimap& operator=(const PrototypeMinimap&)=delete;
    bool Load(const nlohmann::json& sourceScene,const nlohmann::json& sceneIndexArea);
    void Update();
    const minimap_ui::State& State()const{return state;}
    const std::string& Error()const{return error;}
private:
    struct MovingProp {std::size_t index=0;ECS::EntityHandle entity{};};
    minimap_ui::Terrain terrain;
    minimap_ui::State state;
    std::vector<MovingProp> moving;
    std::string error;
};
} // namespace OhosStudy
