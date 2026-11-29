#include "Rendering/RenderWorld.h"
#include <cassert>
#include <vector>

namespace {
std::vector<ECS::Entity> Ids(const RenderWorld& world,const std::vector<std::size_t>& indices)
{
    std::vector<ECS::Entity> result;
    for(const auto index:indices){assert(index<world.entities.size());result.push_back(world.entities[index].entity);}
    return result;
}
}
int main()
{
    RenderWorld world;
    world.entities.resize(7);
    for(std::size_t i=0;i<7;++i)world.entities[i].entity=static_cast<ECS::Entity>(i+1);
    world.entities[0].hasSprite=true;
    world.entities[1].hasCanvas=true;
    world.entities[1].children={4};
    world.entities[2].hasText=true;
    world.entities[3].parent=2;world.entities[3].hasSprite=true;world.entities[3].sprite.isUI=true;
    world.entities[4].hasSprite=true;world.entities[4].sprite.isUI=true; // orphan UI stays outside both passes
    world.entities[5].hasMesh=true; // pure 3D stays outside Canvas
    world.entities[6].hasSprite=true;world.entities[6].visible=false;
    world.rootEntities={6,3,2,1,5,7};
    world.RebuildIndex();
    assert((Ids(world,world.world2DRootIndices)==std::vector<ECS::Entity>{3,1,7}));
    assert((Ids(world,world.canvasRootIndices)==std::vector<ECS::Entity>{2}));

    const RenderWorld published=world;
    // Reparenting and component changes rebuild routing, without a stale
    // cross-frame type/visibility cache. Equal-layer root order is retained.
    world.entities[2].parent=2;world.entities[1].children.push_back(3);
    world.rootEntities={6,2,1,5,7};
    world.entities[6].hasSprite=false;world.entities[6].hasCanvas=true;
    world.RebuildIndex();
    assert((Ids(world,world.world2DRootIndices)==std::vector<ECS::Entity>{1}));
    assert((Ids(world,world.canvasRootIndices)==std::vector<ECS::Entity>{2,7}));
    assert((Ids(published,published.world2DRootIndices)==std::vector<ECS::Entity>{3,1,7}));

    // Removal and a reused compact entity ID must be classified anew.
    world.entities.erase(world.entities.begin());
    RenderWorldEntity replacement;replacement.entity=1;replacement.hasCanvas=true;
    world.entities.push_back(replacement);world.RebuildIndex();
    assert(world.world2DRootIndices.empty());
    assert((Ids(world,world.canvasRootIndices)==std::vector<ECS::Entity>{2,1,7}));
    world.BeginBuild(world.entities.size(),true);
    assert(world.world2DRootIndices.empty()&&world.canvasRootIndices.empty());
    assert(published.canvasRootIndices.size()==1);
}
