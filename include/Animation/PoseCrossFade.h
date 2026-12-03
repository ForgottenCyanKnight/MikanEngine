#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

namespace Animation {
// Blend imported local TRS before hierarchy composition. This avoids shearing
// a rotating limb by interpolating global or final skin matrices. A new Start
// snapshots the displayed pose, including an interrupted earlier transition.
class PoseCrossFade {
public:
    void Reset(){source_.clear();elapsed_=duration_=0;}
    void Start(std::span<const glm::mat4> displayed,float seconds){
        Reset();if(displayed.empty()||!std::isfinite(seconds)||seconds<=0)return;
        source_.assign(displayed.begin(),displayed.end());duration_=seconds;
    }
    bool Active()const{return !source_.empty()&&elapsed_<duration_;}
    float Weight()const{return Active()?std::clamp(elapsed_/duration_,0.f,1.f):1.f;}
    void Advance(float seconds){if(Active()&&std::isfinite(seconds)&&seconds>0)elapsed_=std::min(duration_,elapsed_+seconds);}
    std::vector<glm::mat4> Apply(std::span<const glm::mat4> target)const{
        if(!Active()||target.size()!=source_.size())return {target.begin(),target.end()};
        const float t=Weight(),smooth=t*t*(3-2*t);
        if(smooth<=0)return source_;
        std::vector<glm::mat4> result;result.reserve(target.size());
        for(size_t i=0;i<target.size();++i)result.push_back(Blend(source_[i],target[i],smooth));
        return result;
    }
    static glm::mat4 Blend(const glm::mat4& from,const glm::mat4& to,float weight){
        if(weight<=0)return from;if(weight>=1)return to;
        const auto a=Decompose(from),b=Decompose(to);
        auto rotation=b.rotation;if(glm::dot(a.rotation,rotation)<0)rotation=-rotation;
        const auto mixed=glm::normalize(glm::slerp(a.rotation,rotation,weight));
        return glm::translate(glm::mat4(1),glm::mix(a.position,b.position,weight))*glm::mat4_cast(mixed)*
            glm::scale(glm::mat4(1),glm::mix(a.scale,b.scale,weight));
    }
private:
    struct Trs {glm::vec3 position;glm::quat rotation;glm::vec3 scale;};
    static Trs Decompose(const glm::mat4& matrix){
        glm::mat3 basis(matrix);glm::vec3 scale(glm::length(basis[0]),glm::length(basis[1]),glm::length(basis[2]));
        if(glm::determinant(basis)<0)scale.x=-scale.x;
        for(int axis=0;axis<3;++axis){if(std::abs(scale[axis])>1e-8f)basis[axis]/=scale[axis];
            else{basis[axis]=glm::vec3(0);basis[axis][axis]=1;}}
        auto rotation=glm::quat_cast(basis);const float length=glm::length(rotation);
        rotation=std::isfinite(length)&&length>1e-8f?rotation/length:glm::quat(1,0,0,0);
        return {glm::vec3(matrix[3]),rotation,scale};
    }
    std::vector<glm::mat4> source_;
    float elapsed_=0,duration_=0;
};
}
