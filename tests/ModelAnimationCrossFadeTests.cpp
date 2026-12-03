#include "Rendering/ModelRenderer.h"
#include <iostream>
#include <stdexcept>
namespace {
void Need(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
float Difference(const std::vector<glm::mat4>& a,const std::vector<glm::mat4>& b){Need(a.size()==b.size(),"Palette sizes differ");float d=0;for(size_t i=0;i<a.size();++i)for(int c=0;c<4;++c)for(int r=0;r<4;++r)d=std::max(d,std::abs(a[i][c][r]-b[i][c][r]));return d;}
}
int main()try{
    ModelRenderer actor,other;Need(actor.LoadAnimationOnly(MIKAN_GLTF_SKIN_FIXTURE)&&other.LoadAnimationOnly(MIKAN_GLTF_SKIN_FIXTURE),"Fixture import failed");
    actor.PlayAnimation(0,false);actor.UpdateAnimation(.5f);const auto before=actor.GetBoneMatrices();
    other.PlayAnimation(0,false);other.UpdateAnimation(.2f);const auto isolated=other.GetBoneMatrices();
    const auto cached=ModelLoader::SampleAnimationPose(actor.GetAnimationAsset(),0,0);Need(cached!=nullptr,"Missing cached target pose");const auto immutable=cached->boneMatrices;
    actor.CrossFadeAnimation(0,false,1);actor.SetAnimationSpeed(0);actor.UpdateAnimation(0);
    Need(Difference(actor.GetBoneMatrices(),before)<1e-5f,"Crossfade first frame snapped");
    actor.UpdateAnimation(.5f);const auto middle=actor.GetBoneMatrices();
    Need(Difference(middle,before)>.02f&&Difference(middle,immutable)>.02f,"Production palette did not blend");
    Need(Difference(other.GetBoneMatrices(),isolated)==0,"Another entity's pose changed");
    Need(Difference(cached->boneMatrices,immutable)==0,"Shared cached target was mutated");
    actor.CrossFadeAnimation(0,false,.5f);actor.UpdateAnimation(0);Need(Difference(actor.GetBoneMatrices(),middle)<1e-5f,"Interrupted production blend snapped");
    actor.SetAnimationPlaying(false);actor.UpdateAnimation(.25f);Need(Difference(actor.GetBoneMatrices(),middle)<1e-5f,"Paused blend advanced");
    actor.SetAnimationPlaying(true);actor.UpdateAnimation(.5f);Need(Difference(actor.GetBoneMatrices(),immutable)<1e-5f,"Production blend did not reach target");
    Need(actor.GetAnimationPoseIdentity()==cached.get(),"Finished blend did not return to shared pose");
    actor.PlayAnimation(0,true);actor.SetAnimationSpeed(1);actor.UpdateAnimation(.4f);
    actor.RequestAnimation(0,true,.1f,1);Need(actor.GetAnimationTime()==0,"Revision did not restart same clip");
    actor.UpdateAnimation(.05f);actor.RequestAnimation(0,true,.1f,1);Need(actor.GetAnimationTime()>.04f,"Same request restarted every frame");
    actor.RequestAnimation(0,true,.1f,2);Need(actor.GetAnimationTime()==0,"Repeated action did not restart");
    actor.PlayAnimation(0,false);actor.SetAnimationPlaying(false);actor.UpdateAnimation(0);
    Need(actor.SetAnimationOverlay(0,.5f,1,"JointRoot"),"Root overlay mask not found");actor.UpdateAnimation(0);
    const auto half=ModelLoader::SampleAnimationPose(actor.GetAnimationAsset(),0,.5f);
    Need(half&&Difference(actor.GetBoneMatrices(),half->boneMatrices)<1e-5f,"Upper-body root and descendants did not sample while paused");
    Need(actor.SetAnimationOverlay(0,.5f,1,"Tail"),"Descendant overlay mask not found");actor.UpdateAnimation(0);
    auto tailOnly=cached->localTransforms;const auto asset=actor.GetAnimationAsset();
    for(size_t i=0;i<asset->bindBones.size();++i)if(asset->bindBones[i].name=="Tail")tailOnly[i]=half->localTransforms[i];
    ModelRenderer maskReference;Need(maskReference.LoadAnimationOnly(MIKAN_GLTF_SKIN_FIXTURE)&&maskReference.ApplyBoneLocalPose(tailOnly),"Mask reference failed");
    Need(Difference(actor.GetBoneMatrices(),maskReference.GetBoneMatrices())<1e-5f,"Child mask changed its excluded animated parent or missed the child");
    Need(!actor.SetAnimationOverlay(0,.5f,1,"missing"),"Unknown overlay root was accepted");actor.UpdateAnimation(0);
    Need(Difference(actor.GetBoneMatrices(),immutable)<1e-5f,"Unknown root applied a full-body overlay");
    actor.SetAnimationOverlay(0,.5f,1,"JointRoot");actor.UpdateAnimation(0);
    Need(actor.SetAnimationOverlay(-1,0,1),"Overlay could not be disabled");actor.UpdateAnimation(0);
    Need(actor.GetAnimationPoseIdentity()==cached.get(),"Disabled overlay did not return to shared base pose");
    actor.SetAnimationOverlay(-1,0,1);Need(!actor.AdvanceAnimationState(0),"Disabled overlay causes repeated sampling of a paused actor");
    Need(actor.SetAnimationOverlayBlend(0,0,1,"JointRoot",0,.5f,1),"Secondary aim layer rejected");actor.UpdateAnimation(0);
    Need(Difference(actor.GetBoneMatrices(),half->boneMatrices)<1e-5f,"Full secondary aim weight did not reach the target pose");
    actor.SetAnimationOverlay(-1,0,1);actor.UpdateAnimation(0);actor.SetAnimationSpeed(0);actor.SetAnimationPlaying(true);
    Need(actor.SetAnimationOverlayBlend(0,.5f,1,"JointRoot",-1,0,0,1,1),"Transitioning weapon layer rejected");actor.UpdateAnimation(0);
    Need(Difference(actor.GetBoneMatrices(),immutable)<1e-5f,"Weapon layer snapped on equip");
    actor.UpdateAnimation(.5f);const auto layeredMiddle=actor.GetBoneMatrices();
    Need(Difference(layeredMiddle,immutable)>.01f&&Difference(layeredMiddle,half->boneMatrices)>.01f,"Weapon layer failed to interpolate");
    actor.SetAnimationPlaying(false);actor.UpdateAnimation(.25f);Need(Difference(actor.GetBoneMatrices(),layeredMiddle)<1e-5f,"Paused weapon transition advanced");
    actor.SetAnimationPlaying(true);actor.UpdateAnimation(.5f);Need(Difference(actor.GetBoneMatrices(),half->boneMatrices)<1e-5f,"Weapon layer transition did not finish");
    std::cout<<"PASS: production entity-local palettes, interruption, pause, shared cache, restart revisions and descendant-masked overlays\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
