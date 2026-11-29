#include "Animation/SpriteClipPlayer.h"
#include <cassert>
#include <iostream>
int main(){
    using namespace Animation;
    SpriteClip attack;attack.duration=.5;attack.frames={{0,"windup"},{.25,"hit"},{.4,"recover"}};attack.events={{0,"enter"},{.25,"sound"},{.5,"exit"}};
    attack.properties={{"AttackArea","m_IsActive",{{0,0},{.25,1},{.4,0}}}};
    SpriteClipPlayer p;p.Play(&attack);assert(p.Sprite()=="windup");assert(p.Property("AttackArea","m_IsActive",9)==0);
    const auto crossed=p.Advance(.45);assert((crossed==std::vector<std::string>{"enter","sound"}));assert(p.Sprite()=="recover");assert(p.Property("AttackArea","m_IsActive",9)==0);
    assert((p.Advance(.2)==std::vector<std::string>{"exit"}));assert(p.Finished());assert(p.Advance(1).empty());
    p.Seek(.3);assert(p.Sprite()=="hit");assert(p.Property("AttackArea","m_IsActive")==1);
    attack.loop=true;p.Play(&attack);const auto loops=p.Advance(1.1);assert((loops==std::vector<std::string>{"enter","sound","exit","enter","sound","exit","enter"}));assert(!p.Finished());
    SpriteClipPlayer at30,at60,at120;at30.Play(&attack);at60.Play(&attack);at120.Play(&attack);std::vector<std::string> e30,e60,e120;
    for(int i=0;i<30;i++){auto e=at30.Advance(1./30);e30.insert(e30.end(),e.begin(),e.end());}
    for(int i=0;i<60;i++){auto e=at60.Advance(1./60);e60.insert(e60.end(),e.begin(),e.end());}
    for(int i=0;i<120;i++){auto e=at120.Advance(1./120);e120.insert(e120.end(),e.begin(),e.end());}
    assert(at30.Sprite()==at120.Sprite());assert(at30.Sprite()==at60.Sprite());assert(e30==e120);assert(e30==e60);
    bool rejected=false;try{p.Advance(-1);}catch(const std::invalid_argument&){rejected=true;}assert(rejected);
    SpriteClip tint;tint.duration=1;tint.properties={{"","color",{{0,1,0,0},{1,0,0,0}},true}};p.Play(&tint);p.Seek(.5);assert(std::abs(p.Property("","color")-.5f)<1e-6f);
    std::cout<<"Sprite clip frame, property, event, loop and frame-rate contracts passed\n";
}
