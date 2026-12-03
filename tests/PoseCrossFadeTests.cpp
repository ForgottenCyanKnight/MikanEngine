#include "Animation/PoseCrossFade.h"
#include <iostream>
#include <limits>
#include <stdexcept>
namespace {
void Need(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
float Difference(const glm::mat4& a,const glm::mat4& b){float d=0;for(int c=0;c<4;++c)for(int r=0;r<4;++r)d=std::max(d,std::abs(a[c][r]-b[c][r]));return d;}
glm::mat4 Pose(float x,float angle){return glm::translate(glm::mat4(1),{x,0,0})*glm::mat4_cast(glm::angleAxis(angle,glm::vec3(0,1,0)));}
}
int main()try{
    const std::vector<glm::mat4> a{Pose(0,0)},b{Pose(10,glm::half_pi<float>())},c{Pose(-10,-glm::half_pi<float>())};
    Animation::PoseCrossFade fade;Need(Difference(fade.Apply(b)[0],b[0])==0,"Default path changed pose");
    fade.Start(a,1);Need(Difference(fade.Apply(b)[0],a[0])==0,"Transition does not begin at displayed pose");
    fade.Advance(.5f);const auto middle=fade.Apply(b);
    Need(std::abs(middle[0][3].x-5)<1e-5f,"Translation midpoint incorrect");
    for(int i=0;i<3;++i)Need(std::abs(glm::length(glm::vec3(middle[0][i]))-1)<1e-5f,"Matrix interpolation sheared limb");
    Need(std::abs(middle[0][0][0]-std::sqrt(.5f))<1e-5f,"Quaternion midpoint incorrect");
    Animation::PoseCrossFade other;other.Start(a,1);other.Advance(.25f);const auto isolated=other.Apply(b);
    fade.Start(middle,.4f);Need(Difference(fade.Apply(c)[0],middle[0])==0,"Interrupted blend snapped to old clip");
    fade.Advance(.2f);const auto interrupted=fade.Apply(c);
    Need(std::abs(interrupted[0][3].x+2.5f)<1e-5f,"Interrupted translation midpoint incorrect");
    Need(Difference(other.Apply(b)[0],isolated[0])==0,"Entity blend state is shared");
    const auto frozen=fade.Apply(c);fade.Advance(-1);fade.Advance(std::numeric_limits<float>::quiet_NaN());
    Need(Difference(fade.Apply(c)[0],frozen[0])==0,"Invalid delta advanced transition");
    fade.Advance(.2f);Need(!fade.Active()&&Difference(fade.Apply(c)[0],c[0])==0,"Finished transition did not restore target exactly");
    const auto mirrored=Animation::PoseCrossFade::Blend(glm::scale(glm::mat4(1),{-1,1,1}),glm::scale(glm::mat4(1),{-2,1,1}),.5f);
    Need(std::abs(mirrored[0][0]+1.5f)<1e-5f&&std::abs(mirrored[1][1]-1)<1e-5f,"Signed scale was lost");
    const auto q=glm::angleAxis(.7f,glm::vec3(0,1,0));const auto sign=Animation::PoseCrossFade::Blend(glm::mat4_cast(q),glm::mat4_cast(-q),.5f);
    Need(Difference(sign,glm::mat4_cast(q))<1e-5f,"Equivalent quaternion signs take long arc");
    fade.Start(a,0);Need(!fade.Active()&&Difference(fade.Apply(b)[0],b[0])==0,"Zero-duration transition changed hard cut");
    std::cout<<"PASS: local-TRS rotation, interruption continuity, independent state, signed scale and exact endpoints\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
