#include "PrototypeMinimap.h"
// Source scene_definition.cpp, terrain/heightmap_terrain.cpp and minimap_hud.h
// at 26b899c040728b3ef3fc5af492f3d0b8d270b707; renderer/IO calls are native
// engine adapters. Upstream notice: gameplay/source/LICENSE.upstream.txt.
#include "Core/ProjectManager.h"
#include "ECS/SceneECS.h"
#include "Rendering/HeightmapLoader.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace OhosStudy {
namespace {
using Json=nlohmann::json;
constexpr std::uint32_t NoParent=0xffffffffu;
glm::vec3 Vector(const Json& value,glm::vec3 fallback){
    if(!value.is_array()||value.size()<3)return fallback;
    glm::vec3 result{value.at(0).get<float>(),value.at(1).get<float>(),value.at(2).get<float>()};
    if(!std::isfinite(result.x)||!std::isfinite(result.y)||!std::isfinite(result.z))throw std::runtime_error("Non-finite source minimap transform");
    return result;
}
glm::mat4 Transform(const Json& entity){
    const auto transform=entity.value("transform",Json::object());
    const auto position=Vector(transform.value("position",Json::array()),{0,0,0});
    const auto scale=Vector(transform.value("scale",Json::array()),{1,1,1});
    const auto q=transform.value("rotation",Json::array({1,0,0,0}));
    glm::quat rotation(1,0,0,0);
    if(q.is_array()&&q.size()>=4)rotation={q.at(0).get<float>(),q.at(1).get<float>(),q.at(2).get<float>(),q.at(3).get<float>()};
    const float length=glm::length(rotation);rotation=std::isfinite(length)&&length>=1e-6f?rotation/length:glm::quat(1,0,0,0);
    return glm::translate(glm::mat4(1),position)*glm::mat4_cast(rotation)*glm::scale(glm::mat4(1),scale);
}
bool Visible(const Json& entity){return entity.value("render",Json::object()).value("visible",true);}
bool Cube(const Json& entity){
    if(!entity.contains("mesh"))return false;
    auto path=entity.at("mesh").value("modelPath",std::string{});
    for(char& character:path){if(character=='\\')character='/';else if(character>='A'&&character<='Z')character=char(character-'A'+'a');}
    return path.find("base model/cube.glb")!=std::string::npos||path.find("basemodel/cube.glb")!=std::string::npos;
}
bool StaticBody(const Json& entity){return !entity.contains("rigidBody")||entity.at("rigidBody").value("type",-1)==0;}
bool Ground(const Json& entity){
    if(!Cube(entity)||!StaticBody(entity))return false;
    const auto scale=glm::abs(Vector(entity.value("transform",Json::object()).value("scale",Json::array()),{1,1,1}));
    return scale.x>=8&&scale.z>=8&&scale.y<=std::min(scale.x,scale.z)*.1f;
}
std::uint32_t Parent(const Json& entity){return entity.value("hierarchy",Json::object()).value("parent",NoParent);}
float Sample(const HeightmapPixels16& map,float u,float v){
    const float x=std::clamp(u,0.f,1.f)*float(map.width-1),y=(1-std::clamp(v,0.f,1.f))*float(map.height-1);
    const auto x0=std::uint32_t(x),y0=std::uint32_t(y),x1=std::min(x0+1,map.width-1),y1=std::min(y0+1,map.height-1);
    const auto at=[&](std::uint32_t px,std::uint32_t py){return map.samples[std::size_t(py)*map.width+px]/65535.f;};
    const float a=at(x0,y0)+(at(x1,y0)-at(x0,y0))*(x-x0),b=at(x0,y1)+(at(x1,y1)-at(x0,y1))*(x-x0);
    return a+(b-a)*(y-y0);
}
std::string LogicalHeightmap(std::string path){
    std::replace(path.begin(),path.end(),'\\','/');
    if(path.empty())return path;
    if(path.front()=='/'||path.find(':')!=std::string::npos||path.find("..")!=std::string::npos)throw std::runtime_error("Minimap heightmap must be project-relative");
    return path.starts_with("assets/")?path:"assets/"+path;
}
}

bool PrototypeMinimap::Load(const Json& source,const Json& index){
    state={};terrain={};moving.clear();error.clear();
    try{
        if(!source.is_object()||!source.contains("entities")||!source.at("entities").is_array())throw std::runtime_error("Minimap source has no entity array");
        const auto& entities=source.at("entities");const auto game=source.value("gameplay",Json::object());
        state.demoPropsEnabled=game.value("demoPropsEnabled",true);
        const auto water=source.value("water",Json::object());
        state.waterHeight=(source.contains("water")&&water.value("enabled",true))?water.value("height",-2.6f):-2.6f;
        float groundOffset=0;
        for(const auto& entity:entities)if(Ground(entity)){
            const auto transform=entity.value("transform",Json::object());
            const auto position=Vector(transform.value("position",Json::array()),{0,0,0});
            const auto scale=Vector(transform.value("scale",Json::array()),{1,1,1});
            groundOffset=-.94f-position.y-std::abs(scale.y);break;
        }
        std::unordered_map<std::uint32_t,const Json*> authored;
        for(const auto& entity:entities)authored.emplace(entity.value("id",0u),&entity);
        std::unordered_map<std::uint32_t,glm::mat4> matrices;
        std::unordered_set<std::uint32_t> visiting;
        std::function<glm::mat4(std::uint32_t)> world=[&](std::uint32_t id){
            if(const auto found=matrices.find(id);found!=matrices.end())return found->second;
            const auto found=authored.find(id);if(found==authored.end())throw std::runtime_error("Missing source terrain parent");
            if(!visiting.insert(id).second)throw std::runtime_error("Source terrain hierarchy cycle");
            auto matrix=Transform(*found->second);const auto parent=Parent(*found->second);
            if(parent!=NoParent)matrix=world(parent)*matrix;
            visiting.erase(id);matrices.emplace(id,matrix);return matrix;
        };
        std::unordered_map<std::uint32_t,ECS::EntityHandle> runtime;
        std::unordered_set<std::uint32_t> movingIds;
        if(index.contains("entities")&&index.at("entities").is_array())for(const auto& entry:index.at("entities")){
            if(entry.value("role",std::string{})!="source"||!entry.contains("sourceId"))continue;
            const auto id=entry.at("sourceId").get<std::uint32_t>();
            const auto entity=ECS::SceneECS::GetInstance().FindByName(entry.value("name",std::string{}));
            if(entity!=ECS::INVALID_ENTITY&&ECS::Coordinator::GetInstance().IsAlive(entity))runtime.emplace(id,ECS::Coordinator::GetInstance().GetEntityHandle(entity));
            const auto body=entry.value("bodyType",std::string{});if(body=="dynamic"||body=="kinematic")movingIds.insert(id);
        }
        std::vector<glm::vec3> vertices;std::size_t cubeCount=0,terrainCount=0;
        for(const auto& entity:entities){
            const auto id=entity.value("id",0u);const bool visible=Visible(entity),ground=Ground(entity);
            // Exact source importAsStaticCube qualification and 256-object cap.
            if(Cube(entity)&&visible&&StaticBody(entity)&&Parent(entity)==NoParent&&!ground&&cubeCount<256){
                auto matrix=Transform(entity);matrix[3].y+=groundOffset;
                state.props.push_back({matrix,true,true,false});++cubeCount;
                if(movingIds.contains(id)||entity.contains("motionParent")||entity.value("dynamicBody",false))
                    if(const auto found=runtime.find(id);found!=runtime.end())moving.push_back({state.props.size()-1,found->second});
            }
            if(!entity.contains("terrain")||!visible)continue;
            const auto& settings=entity.at("terrain");if(!settings.value("enabled",true))continue;
            if(++terrainCount>4)throw std::runtime_error("Source minimap exceeds four terrain entities");
            const auto size=settings.value("worldSize",Json::array({256,256}));
            const float sx=size.at(0).get<float>(),sz=size.at(1).get<float>();
            const float heightScale=settings.value("heightScale",64.f),heightOffset=settings.value("heightOffset",0.f);
            const int chunks=settings.value("chunkCount",8),patch=settings.value("patchResolution",33),intervals=patch-1;
            if(!std::isfinite(sx)||!std::isfinite(sz)||sx<=0||sz<=0||chunks<1||chunks>16||patch<2||patch>129||chunks*intervals>512)throw std::runtime_error("Invalid source minimap terrain dimensions");
            const std::size_t count=std::size_t(chunks)*chunks*patch*patch;
            if(vertices.size()+count>1100000)throw std::runtime_error("Source minimap terrain vertex budget exceeded");
            HeightmapPixels16 pixels;pixels.width=pixels.height=2;pixels.samples.assign(4,0);
            auto path=settings.value("sculptedHeightmapPath",std::string{});if(path.empty())path=settings.value("heightmapPath",std::string{});
            if(!path.empty()){
                std::string message;
                if(!HeightmapLoader::LoadPng16(ProjectManager::GetInstance().ResolveAssetPath(LogicalHeightmap(path)),pixels,&message))throw std::runtime_error("Minimap heightmap "+path+": "+message);
                if(pixels.width<2||pixels.height<2||pixels.width>4096||pixels.height>4096)throw std::runtime_error("Source minimap heightmap dimensions outside 2..4096");
            }
            auto matrix=world(id);matrix[3].y+=groundOffset;vertices.reserve(vertices.size()+count);
            // Preserve patch-boundary duplicate samples and source float math.
            for(int cz=0;cz<chunks;++cz)for(int cx=0;cx<chunks;++cx)for(int z=0;z<=intervals;++z)for(int x=0;x<=intervals;++x){
                const float u=float(cx*intervals+x)/float(chunks*intervals),v=float(cz*intervals+z)/float(chunks*intervals);
                const auto position=glm::vec3(matrix*glm::vec4((u-.5f)*sx,Sample(pixels,u,v)*heightScale+heightOffset,(v-.5f)*sz,1));
                if(!std::isfinite(position.x)||!std::isfinite(position.y)||!std::isfinite(position.z))throw std::runtime_error("Non-finite source minimap terrain vertex");
                vertices.push_back(position);
            }
        }
        terrain.Build(vertices);state.terrain=terrain.ready?&terrain:nullptr;
        Update();return true;
    }catch(const std::exception& failure){error=failure.what();state={};state.terrain=nullptr;moving.clear();return false;}
}

void PrototypeMinimap::Update(){
    auto& scene=ECS::SceneECS::GetInstance();auto& ecs=ECS::Coordinator::GetInstance();
    for(const auto& item:moving){auto& prop=state.props[item.index];
        if(!ecs.IsAlive(item.entity)){prop.visible=false;continue;}
        prop.matrix=scene.GetWorldMatrix(item.entity.entity);prop.visible=scene.IsVisible(item.entity.entity);
    }
}
} // namespace OhosStudy
