#include "Rendering/ModelVisualEffects.h"
#include <iostream>
#include <limits>
#include <stdexcept>
namespace {void Need(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}}
int main()try{
    struct Instance{glm::uvec4 skinData{135,1,0,0};glm::vec4 materialData{0,0,0,2.5f};} actor,other;
    RenderMaterialData material;material.overrideSurface=false;material.dissolve=.375f;material.instanceMarker={1,0,.5f,1};
    for(int mode=0;mode<4;++mode){
        material.debugView=mode;Rendering::ApplyModelVisualEffects(actor,&material);
        Need(actor.skinData.x==135&&actor.skinData.y==1,"Visual effects overwrote shared skeleton palette");
        Need(std::bit_cast<float>(actor.skinData.z)==.375f,"Dissolve lost float precision");
        const auto packed=actor.skinData.w;
        Need((packed>>30)==uint32_t(mode)&&((packed>>24)&63)==63,"Debug mode or marker strength lost bits");
        Need((packed&255)==255&&((packed>>8)&255)==0&&((packed>>16)&255)==128,"Marker color channels changed");
    }
    Need(other.skinData==glm::uvec4(135,1,0,0),"Another instance was modified");
    Rendering::ApplyModelVisualEffects(actor,nullptr);Need(actor.skinData==other.skinData,"Removing effects did not preserve palette/defaults");
    material.dissolve=std::numeric_limits<float>::quiet_NaN();material.instanceMarker={-1,2,0,std::numeric_limits<float>::infinity()};material.debugView=99;
    Rendering::ApplyModelVisualEffects(actor,&material);
    Need(actor.skinData.z==0&&((actor.skinData.w>>24)&63)==0,"Invalid values reached shader as non-finite dissolve/strength");
    Need((actor.skinData.w>>30)==3&&((actor.skinData.w>>8)&255)==255,"Presentation inputs were not clamped");
    Rendering::ConfigureModelEmissionBuffer(actor,true);Need(actor.materialData.w==-3.5f,"RGB emission profile did not preserve intensity");
    Rendering::ConfigureModelEmissionBuffer(actor,true);Need(actor.materialData.w==-3.5f,"Cached indirect intensity was encoded twice");
    Rendering::ConfigureModelEmissionBuffer(actor,false);Need(actor.materialData.w==2.5f,"Leaving emission profile did not restore intensity");
    std::cout<<"PASS: per-instance effects, preserved palette, exact dissolve, marker/debug packing and invalid-value handling\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
