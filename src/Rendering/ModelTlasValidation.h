#pragma once
#include <glm/glm.hpp>
#include <vector>
#include <cmath>
// A path-stable model can be reimported with different node instances. Disk TLAS
// leaves must still cover every current submesh and its current bounds; otherwise
// a valid old tree silently culls new terrain. Also reject malformed child graphs.
template<class Nodes,class Bounds>
bool ModelTlasMatchesGeometry(const Nodes& nodes,const Bounds& bounds,int root){
 if(bounds.empty()||nodes.size()!=bounds.size()*2-1||root<0||size_t(root)>=nodes.size())return false;
 std::vector<bool> seen(nodes.size()),leaves(bounds.size());std::vector<int> pending{root};size_t leafCount=0,nodeCount=0;
 const float epsilon=.0001f;
 while(!pending.empty()){
  int i=pending.back();pending.pop_back();if(i<0||size_t(i)>=nodes.size()||seen[i])return false;seen[i]=true;++nodeCount;
  const auto& node=nodes[i];for(int axis=0;axis<3;++axis)if(!std::isfinite(node.boundsMin[axis])||!std::isfinite(node.boundsMax[axis])||node.boundsMin[axis]>node.boundsMax[axis])return false;
  if(node.isLeaf){int index=node.subMeshIndex;if(index<0||size_t(index)>=bounds.size()||leaves[index])return false;leaves[index]=true;++leafCount;
   for(int axis=0;axis<3;++axis)if(std::abs(node.boundsMin[axis]-bounds[index].min[axis])>epsilon||std::abs(node.boundsMax[axis]-bounds[index].max[axis])>epsilon)return false;
  }else for(int child:{node.left,node.right}){
   if(child<0||size_t(child)>=nodes.size())return false;
   for(int axis=0;axis<3;++axis)if(nodes[child].boundsMin[axis]<node.boundsMin[axis]-epsilon||nodes[child].boundsMax[axis]>node.boundsMax[axis]+epsilon)return false;
   pending.push_back(child);
  }
 }
 return nodeCount==nodes.size()&&leafCount==bounds.size();
}
