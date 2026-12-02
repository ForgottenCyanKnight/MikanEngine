#include "Rendering/ModelTlasValidation.h"
#include <stdexcept>
#include <iostream>
struct Node{glm::vec3 boundsMin{0},boundsMax{1};int isLeaf=1,subMeshIndex=0,left=-1,right=-1;};
struct Bounds{glm::vec3 min{0},max{1};};
void check(bool x){if(!x)throw std::runtime_error("TLAS cache validation regression");}
int main(){std::vector<Node> n(3);n[0].isLeaf=0;n[0].left=1;n[0].right=2;n[2].subMeshIndex=1;std::vector<Bounds>b(2);check(ModelTlasMatchesGeometry(n,b,0));
 auto larger=b;larger.push_back({});check(!ModelTlasMatchesGeometry(n,larger,0));
 auto moved=b;moved[1].min.x=.5;check(!ModelTlasMatchesGeometry(n,moved,0));
 n[2].subMeshIndex=0;check(!ModelTlasMatchesGeometry(n,b,0));n[2].subMeshIndex=1;n[0].right=0;check(!ModelTlasMatchesGeometry(n,b,0));
 std::cout<<"PASS: valid TLAS, changed population/bounds, duplicate leaves and child cycles\n";
}
