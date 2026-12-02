#include "Rendering/ClipStack2D.h"
#include <iostream>
#include <limits>
#include <stdexcept>
static void Check(bool b,const char* m){if(!b)throw std::runtime_error(m);}
int main()try{
    Rendering2D::ClipStack stack;stack.Reset(100,80);stack.Push({10,10},{60,50});auto first=stack.Key();
    stack.Push({40,-20},{90,50});auto second=stack.Key();
    Check(stack.Current().min==glm::vec2(40,10)&&stack.Current().max==glm::vec2(70,30),"nested intersection mismatch");
    stack.Pop();Check(stack.Key()>second&&stack.Current()==stack.Region(first),"pop lost clip state or submission order");
    Check(stack.Region(second).Contains({50,20})&&!stack.Region(second).Contains({20,20}),"submitted clip changed after pop");
    stack.Push({200,200},{2,2});Check(stack.Current().Empty(),"disjoint clip is not empty");stack.Pop();
    stack.Push({0,0},{std::numeric_limits<float>::quiet_NaN(),10});Check(stack.Current().Empty(),"nonfinite clip was accepted");
    stack.RestoreDepth(1);auto pixels=Rendering2D::ClipRect::FromRect({-2.4f,4.2f},{150,90}).ToPixels(100,80);
    Check(pixels.x==0&&pixels.y==4&&pixels.width==100&&pixels.height==76,"pixel clip rounding/clamping mismatch");
    std::cout<<"PASS: nested intersections, immutable submitted scopes, ordering, empty/nonfinite clips and pixel bounds\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
