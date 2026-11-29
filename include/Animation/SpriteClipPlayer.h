#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include <stdexcept>

namespace Animation {
// Renderer/ECS-independent discrete sprite clips. Curves own values, not game
// object pointers. Events are returned to the caller after deterministic steps.
struct SpriteFrame { double time=0; std::string sprite; };
struct SpriteEvent { double time=0; std::string name; };
struct SpritePropertyKey { double time=0; float value=0,inSlope=0,outSlope=0; };
struct SpriteProperty { std::string path,attribute; std::vector<SpritePropertyKey> keys; bool interpolate=false; };
struct SpriteClip {
    double duration=0;
    bool loop=false;
    std::vector<SpriteFrame> frames;
    std::vector<SpriteEvent> events;
    std::vector<SpriteProperty> properties;
};
class SpriteClipPlayer {
public:
    void Play(const SpriteClip* clip){m_clip=clip;m_time=0;m_first=true;}
    void Seek(double time){if(!std::isfinite(time)||time<0)throw std::invalid_argument("Invalid clip time");m_time=time;m_first=false;}
    std::vector<std::string> Advance(double dt){
        if(!std::isfinite(dt)||dt<0)throw std::invalid_argument("Invalid sprite delta");
        std::vector<std::string> result;if(!m_clip)return result;
        const double end=m_time+dt,d=m_clip->duration,epsilon=1e-9;
        if(m_clip->loop&&d>0){
            const auto first=static_cast<long long>(std::floor((m_time+epsilon)/d)),last=static_cast<long long>(std::floor((end+epsilon)/d));
            for(auto cycle=first;cycle<=last;++cycle)for(const auto& e:m_clip->events){double t=cycle*d+e.time;if((t>m_time+epsilon||(m_first&&t==0))&&t<=end+epsilon)result.push_back(e.name);}
        }else for(const auto& e:m_clip->events)if((e.time>m_time+epsilon||(m_first&&e.time==0))&&e.time<=end+epsilon)result.push_back(e.name);
        m_first=false;m_time=end;return result;
    }
    double Time() const {if(!m_clip)return 0;if(m_clip->loop&&m_clip->duration>0){const double t=std::fmod(m_time,m_clip->duration);return m_clip->duration-t<1e-9?0:t;}return std::min(m_time,m_clip->duration);}
    bool Finished() const {return m_clip&&!m_clip->loop&&m_time>=m_clip->duration;}
    std::string Sprite() const {std::string value;if(m_clip)for(const auto& f:m_clip->frames)if(f.time<=Time()+1e-7)value=f.sprite;return value;}
    float Property(const std::string& path,const std::string& attribute,float fallback=0)const{
        if(m_clip)for(const auto& track:m_clip->properties)if(track.path==path&&track.attribute==attribute){
            const double time=Time();
            for(size_t i=0;i<track.keys.size();++i){const auto& key=track.keys[i];if(key.time>time+1e-7)break;fallback=key.value;
                if(track.interpolate&&i+1<track.keys.size()){
                    const auto& next=track.keys[i+1];const double span=next.time-key.time;
                    if(time<next.time&&span>0&&std::isfinite(key.outSlope)&&std::isfinite(next.inSlope)){
                        const double t=std::clamp((time-key.time)/span,0.0,1.0),t2=t*t,t3=t2*t;
                        return float((2*t3-3*t2+1)*key.value+(t3-2*t2+t)*span*key.outSlope+(-2*t3+3*t2)*next.value+(t3-t2)*span*next.inSlope);
                    }
                }
            }break;
        }return fallback;
    }
private:
    const SpriteClip* m_clip=nullptr;
    double m_time=0;
    bool m_first=true;
};
}
