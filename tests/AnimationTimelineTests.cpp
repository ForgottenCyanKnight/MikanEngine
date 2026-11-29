#include "UI/AnimationTimeline.h"
#include "Rendering/DrawState2D.h"
#include "Rendering/TransitionGeometry2D.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <random>

bool Near(double a,double b,double eps=1e-6) { return std::abs(a-b)<eps; }
bool Inside(const std::vector<glm::vec2>& poly,glm::vec2 p) {
    float sign=0;
    for(size_t i=0;i<poly.size();++i) {
        const auto a=poly[i],b=poly[(i+1)%poly.size()];
        const float cross=(b.x-a.x)*(p.y-a.y)-(b.y-a.y)*(p.x-a.x);
        if(std::abs(cross)<1e-8) continue;
        if(sign && sign*cross<0) return false;
        sign=cross;
    }
    return sign!=0;
}
int main() {
    UI::AnimationTimeline a,b;
    for(auto* t : {&a,&b}) {
        t->Add({"x",.1,.4,0,100,UI::Ease::QuadOut});
        t->Add({"x",.5,.2,100,80});
        t->Add({"alpha",0,.2,0,1});
        t->Mark("start",0);t->Mark("switch",.5);t->Mark("done",.7);
    }
    std::vector<std::string> events;
    for(int i=0;i<60;++i) { auto e=a.Advance(1./60);events.insert(events.end(),e.begin(),e.end()); }
    assert((events==std::vector<std::string>{"start","switch","done"}));
    assert(b.Advance(1)==events);
    assert(Near(a.Value("x"),80) && Near(a.Value("x"),b.Value("x")));
    assert(Near(a.Sample("x",.3),75));
    assert(Near(a.Sample("x",.6),90));
    assert(Near(a.Sample("alpha",.1),.5));
    a.Seek(.4);assert(a.Advance(.3)==(std::vector<std::string>{"switch","done"}));
    a.Cancel();assert(a.Advance(50).empty() && Near(a.Time(),.7));
    a.Clear();assert(Near(a.Value("x",42),42));
    a.Add({"loop",.1,.2,2,6,UI::Ease::QuadIn,0,1,true});
    assert(Near(a.Sample("loop",.3),6));
    assert(Near(a.Sample("loop",.4),3)); // reverse evaluates easing at reversed time
    assert(Near(a.Sample("loop",.5),2));
    assert(Near(a.Sample("loop",.9),2));
    a.Add({"idle",0,.2,0,10,UI::Ease::SineInOut,0,-1,true});
    assert(Near(a.Sample("idle",10000.1),5,1e-5));
    bool rejected=false;try {a.Add({"bad",0,0,0,1,UI::Ease::Linear,0,-1});}catch(const std::invalid_argument&){rejected=true;}
    assert(rejected);
    DrawState2D state;glm::mat3 move(1),scale(1);
    move[2]={10,20,1};scale[0][0]=2;scale[1][1]=3;
    state.Push(move,.5);state.Push(scale,.4);
    assert(glm::length(state.Point({4,5})-glm::vec2(18,35))<1e-6);
    assert(Near(state.Color({1,1,1,.5}).a,.1));
    const auto inverse=glm::inverse(state.Current().transform);
    assert(glm::length(glm::vec2(inverse*glm::vec3(state.Point({4,5}),1))-glm::vec2(4,5))<1e-5);
    state.Pop();state.Pop();state.Pop();assert(Near(state.Current().opacity,1));
    state.Push(move,1,BlendMode2D::Additive);state.Push(scale);
    assert(state.Current().blend==BlendMode2D::Additive);
    state.Push(move,1,BlendMode2D::Alpha);assert(state.Current().blend==BlendMode2D::Alpha);
    state.Pop();state.Pop();state.Pop();
    state.Push(scale);state.Reset();assert(glm::length(state.Point({4,5})-glm::vec2(4,5))<1e-6);
    // Compare the reusable CPU mask geometry against the source GLSL formula,
    // including both tile splits, reveal endpoints and three aspect ratios.
    std::mt19937 random(713);std::uniform_real_distribution<float> unit(0,1);
    int checks=0;
    for(auto size : {glm::vec2(1920,1080),glm::vec2(2400,1080),glm::vec2(1024,768)})
      for(float progress : {0.f,.12f,.25f,.5f,.75f,.9f,1.f}) {
        const auto pieces=Rendering2D::DiamondWipe(size,progress);
        const auto extent=size/std::max(size.x,size.y);
        for(int i=0;i<700;++i) {
            const glm::vec2 p{unit(random)*extent.x,unit(random)*extent.y};
            const auto cell=glm::floor(p*10.f),local=p*10.f-cell-glm::vec2(.5);
            const float threshold=1-3*progress+(cell.x+cell.y)/10;
            const bool expected=threshold<=1-std::abs(local.x+local.y) && threshold<=1-std::abs(local.x-local.y);
            bool actual=false;for(const auto& piece:pieces) if(Inside(piece.points,p)) {actual=true;break;}
            assert(actual==expected);++checks;
        }
      }
    std::cout<<"Animation timing, nested draw state, inverse hit tests and "<<checks<<" source shader mask samples passed\n";
}
