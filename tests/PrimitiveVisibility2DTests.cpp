#include "Rendering/PrimitiveVisibility2D.h"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cassert>
#include <iostream>
#include <limits>

namespace {
std::array<glm::vec2,4> Rectangle(glm::vec2 center,glm::vec2 size,float angle=0){
    std::array<glm::vec2,4> points={glm::vec2(-.5f,-.5f),{.5f,-.5f},{.5f,.5f},{-.5f,.5f}};
    const float c=std::cos(angle),s=std::sin(angle);
    for(auto& point:points){point*=size;point=center+glm::vec2(c*point.x-s*point.y,s*point.x+c*point.y);}
    return points;
}
}

int main(){
    using Rendering2D::PrimitiveVisibility;using Rendering2D::PrimitiveVisibility2D;
    PrimitiveVisibility2D visibility;
    visibility.SetView(glm::ortho(-480.f,480.f,-270.f,270.f,-1.f,1.f),960,540);
    assert(visibility.Classify(Rectangle({0,0},{32,32}))==PrimitiveVisibility::Visible);
    for(const auto center:{glm::vec2(-600,0),glm::vec2(600,0),glm::vec2(0,-400),glm::vec2(0,400)})
        assert(visibility.Classify(Rectangle(center,{32,32}))==PrimitiveVisibility::Outside);
    // Crossing and touching screen edges survive; a one-pixel overscan keeps
    // rounding at a rolled/shaken camera edge conservative.
    assert(visibility.Classify(Rectangle({485,0},{12,40}))==PrimitiveVisibility::Visible);
    assert(visibility.Classify(Rectangle({481.25f,0},{1,1}))==PrimitiveVisibility::Visible);
    assert(visibility.Classify(Rectangle({483,0},{1,1}))==PrimitiveVisibility::Outside);
    // A polygon containing the entire viewport has no vertex inside it.
    assert(visibility.Classify(Rectangle({0,0},{4000,4000}))==PrimitiveVisibility::Visible);
    assert(visibility.Classify(Rectangle({0,0},{-100,40},.7f))==PrimitiveVisibility::Visible);

    const glm::vec2 camera{1250,-730};constexpr float roll=.63f,zoom=1.75f;
    const auto view=glm::ortho(-480.f/zoom,480.f/zoom,-270.f/zoom,270.f/zoom,-1.f,1.f)
        *glm::rotate(glm::mat4(1),roll,glm::vec3(0,0,1))*glm::translate(glm::mat4(1),glm::vec3(-camera,0));
    visibility.SetView(view,960,540);
    const auto inverse=glm::inverse(view);
    auto world=[&](glm::vec2 ndc){return glm::vec2(inverse*glm::vec4(ndc,0,1));};
    assert(visibility.Classify(Rectangle(camera,{10,10}))==PrimitiveVisibility::Visible);
    for(const auto ndc:{glm::vec2(2,0),glm::vec2(-2,0),glm::vec2(0,2),glm::vec2(0,-2)})
        assert(visibility.Classify(Rectangle(world(ndc),{10,10},roll))==PrimitiveVisibility::Outside);
    assert(visibility.Classify(Rectangle(world({.99f,.99f}),{40,40},roll))==PrimitiveVisibility::Visible);

    // Only the shader's XY clip region matters. Its clip.z is forced to zero,
    // so an otherwise valid XY sprite may not be rejected by a 3D near/far.
    auto depthView=glm::mat4(1);depthView[3][2]=100000;
    visibility.SetView(depthView,960,540);
    assert(visibility.Classify(Rectangle({0,0},{.5f,.5f}))==PrimitiveVisibility::Visible);
    // Support positive nonconstant homogeneous W without dividing by it.
    auto perspective=glm::mat4(1);perspective[0][3]=.25f;perspective[3][3]=2;
    visibility.SetView(perspective,960,540);
    assert(visibility.Classify(Rectangle({0,0},{1,1}))==PrimitiveVisibility::Visible);
    assert(visibility.Classify(Rectangle({0,8},{1,1}))==PrimitiveVisibility::Outside);
    perspective[3][3]=-2;visibility.SetView(perspective,960,540);
    assert(visibility.Classify(Rectangle({0,0},{1,1}))==PrimitiveVisibility::Outside);

    visibility.SetView(glm::mat4(1),960,540);
    const std::array<glm::vec2,4> fan={glm::vec2(0,0),{.5f,0},{0,.5f},{0,.5f}};
    assert(visibility.Classify(fan)==PrimitiveVisibility::Visible);
    const std::array<glm::vec2,4> bowTie={glm::vec2(-.5f,-.5f),{.5f,.5f},{-.5f,.5f},{.5f,-.5f}};
    assert(visibility.Classify(bowTie)==PrimitiveVisibility::Visible);
    assert(visibility.Classify(Rectangle({0,0},{0,1}))==PrimitiveVisibility::Degenerate);
    auto invalid=Rectangle({0,0},{1,1});invalid[2].x=std::numeric_limits<float>::quiet_NaN();
    assert(visibility.Classify(invalid)==PrimitiveVisibility::Invalid);
    assert(visibility.Classify(Rectangle({10,0},{1,1}),false)==PrimitiveVisibility::Visible);
    auto invalidView=glm::mat4(1);invalidView[0][0]=std::numeric_limits<float>::quiet_NaN();
    visibility.SetView(invalidView,960,540);
    assert(visibility.Classify(Rectangle({10,0},{1,1}))==PrimitiveVisibility::Visible);
    std::cout<<"Primitive visibility: rotated/zoomed views, XY-only clipping, mirrored extents, borders, fan triangles and invalid values passed\n";
}
