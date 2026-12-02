#include "Rendering/LightField2D.h"
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void Need(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
bool Near(glm::vec3 a,glm::vec3 b){return glm::length(a-b)<1e-5f;}
}
int main()try{
    using namespace Rendering2D;
    LightField2D field;Need(Near(field.Sample({0,0}),{0,0,0}),"empty field is not dark");
    field.lights.push_back({{2,3},4,{1,.5f,.25f},2});
    Need(Near(field.Sample({2,3}),{2,1,.5f}),"center intensity/color incorrect");
    Need(Near(field.Sample({4,3}),{1,.5f,.25f}),"smooth midpoint incorrect");
    Need(Near(field.Sample({6,3}),{0,0,0})&&Near(field.Sample({7,3}),{0,0,0}),"light leaks past radius");
    Need(field.IntersectsRect({3,2},{2,2})&&!field.IntersectsRect({6,2},{2,2}),"circle/rectangle boundary incorrect");
    Need(field.IntersectsRect({5,4},{-2,-2}),"negative rectangle size unsupported");
    Need(!field.IntersectsRect({2,3},{0,2}),"empty rectangle intersects");
    field.lights.push_back({{2,3},4,{.5f,1,0},1});
    Need(Near(field.Sample({2,3}),{2.5f,2,.5f}),"multiple light contributions do not add");
    const auto expected=field.Sample({2,3});
    const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    for(const PointLight2D invalid:std::vector<PointLight2D>{{{0,0},0,{1,1,1},1},{{0,0},-1,{1,1,1},1},{{nan,0},2,{1,1,1},1},{{0,0},inf,{1,1,1},1},{{0,0},2,{1,nan,1},1},{{0,0},2,{1,1,1},inf}})
        field.lights.push_back(invalid);
    Need(Near(field.Sample({2,3}),expected),"invalid lights change field");
    Need(Near(field.Sample({nan,0}),{0,0,0}),"invalid query is not rejected");
    Need(!field.IntersectsRect({inf,0},{1,1}),"invalid rectangle is not rejected");
    // World-anchored light projected into two scrolling canvases must provide
    // the same tint at the same world point, including a parallax layer.
    for(float parallax:{1.f,.5f}){
        const glm::vec2 worldLight(2,3),worldPoint(3,3.5f);
        glm::vec3 previous(-1);
        for(float camera:{0.f,20.f}){
            const auto project=[&](glm::vec2 world){return glm::vec2((world.x-camera*parallax)*32+192,(1.875f-world.y)*32+104);};
            LightField2D pixels;pixels.lights.push_back({project(worldLight),4*32,{1,.5f,.25f},2});
            const auto sample=pixels.Sample(project(worldPoint));
            if(camera!=0)Need(Near(sample,previous),"camera scrolling changes world-anchored illumination");
            previous=sample;
        }
    }
    std::cout<<"PASS: smooth radial falloff, boundaries, invalid inputs, additive lights and scrolling projection\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
