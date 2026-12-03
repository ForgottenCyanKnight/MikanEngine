#include "ModelRenderer.h"
#include "Core/RenderGlobals.h"
#include "VulkanManager.h"
#include "Core/Log.h"

#include <cmath>
#include <cstdio>

// ===== 骨骼动画控制 =====
// 动画控制接口独立于 Vulkan 资源创建和命令录制；蒙皮矩阵刷新仍由
// ModelRenderer.cpp 提供，以保持动态 UBO 偏移与渲染绑定状态的单一实现。
bool ModelRenderer::AdvanceAnimationState(float deltaTime) {
    auto& md = m_ModelData;
    const bool blendWasActive=m_AnimationCrossFade.Active();
    const bool layerWasActive=m_OverlayCrossFade.Active();
    if(!m_AnimationBlendPaused)m_AnimationCrossFade.Advance(deltaTime);
    if(!m_AnimationBlendPaused)m_OverlayCrossFade.Advance(deltaTime);
    const bool blendAdvanced=blendWasActive&&!m_AnimationBlendPaused&&std::isfinite(deltaTime)&&deltaTime>0;
    const bool layerAdvanced=layerWasActive&&!m_AnimationBlendPaused&&std::isfinite(deltaTime)&&deltaTime>0;
    const auto& clips = GetAnimationClips();
    if (!md.hasAnimation || clips.empty()) {
        m_AnimationPose.reset();
        return false;
    }

    const int clipCount = (int)clips.size();
    if (md.currentClip < 0 || md.currentClip >= clipCount) {
        md.currentClip = 0;
    }
    if (!md.animPlaying) {
        // A paused/finished renderer still needs an initial pose if it has not
        // sampled one yet; otherwise its existing pose can be reused.
        return m_AnimationPose == nullptr||blendAdvanced||layerAdvanced||m_AnimationOverlayDirty;
    }

    const AnimationClip& clip = clips[md.currentClip];
    md.animTime += deltaTime * md.animSpeed;
    if (clip.duration > 0.0f) {
        if (md.animLoop) {
            md.animTime = fmodf(md.animTime, clip.duration);
        } else if (md.animTime >= clip.duration) {
            md.animTime = clip.duration;
            md.animPlaying = false;
        }
    }

    // [diag] 动画时间异常检测：NaN/Inf 会让骨骼采样与蒙皮矩阵全坏（交换链重建后模型消失排查）
    if (!std::isfinite(md.animTime)) {
        static int s_timeDiag = 0;
        if (s_timeDiag < 5) {
            s_timeDiag++;
            LOGI("[ModelRenderer][diag] ANIM TIME BAD: path='%s' time=%f clip=%d loop=%d playing=%d",
                   m_ModelData.modelPath.c_str(), md.animTime, md.currentClip, md.animLoop ? 1 : 0, md.animPlaying ? 1 : 0);
        }
        md.animTime = 0.0f;
        md.animPlaying = true;
    }

    // The old pose is no longer valid after advancing the state.  The caller
    // will replace it with a worker-produced or synchronous sample.
    m_AnimationPose.reset();
    return true;
}

std::shared_ptr<const AnimationPose> ModelRenderer::SampleCurrentAnimationPose() const
{
    const auto& clips = GetAnimationClips();
    if (!m_AnimationAsset || !m_ModelData.hasAnimation || clips.empty()) {
        return nullptr;
    }
    const int clipIndex = m_ModelData.currentClip;
    if (clipIndex < 0 || clipIndex >= static_cast<int>(clips.size())) {
        return nullptr;
    }
    return ModelLoader::SampleAnimationPose(
        m_AnimationAsset, clipIndex, m_ModelData.animTime);
}

bool ModelRenderer::ApplyAnimationPose(const std::shared_ptr<const AnimationPose>& pose)
{
    if (!pose || pose->boneMatrices.empty()) return false;
    const bool overlay=m_AnimationOverlayReady&&m_AnimationOverlayWeight>0;
    if((m_AnimationCrossFade.Active()||m_OverlayCrossFade.Active()||overlay)&&!pose->localTransforms.empty()){
        auto local=m_AnimationCrossFade.Apply(pose->localTransforms);
        if(overlay){
            const auto upper=ModelLoader::SampleAnimationPose(m_AnimationAsset,m_AnimationOverlayClip,m_AnimationOverlayTime);
            const auto secondary=m_AnimationOverlaySecondaryClip>=0&&m_AnimationOverlaySecondaryWeight>0
                ?ModelLoader::SampleAnimationPose(m_AnimationAsset,m_AnimationOverlaySecondaryClip,m_AnimationOverlaySecondaryTime):nullptr;
            if(upper&&upper->localTransforms.size()==local.size()&&m_AnimationOverlayMask.size()==local.size())for(size_t i=0;i<local.size();++i)
                if(m_AnimationOverlayMask[i]){
                    const auto aim=secondary&&secondary->localTransforms.size()==local.size()
                        ?Animation::PoseCrossFade::Blend(upper->localTransforms[i],secondary->localTransforms[i],m_AnimationOverlaySecondaryWeight):upper->localTransforms[i];
                    local[i]=Animation::PoseCrossFade::Blend(local[i],aim,m_AnimationOverlayWeight);
                }
        }
        if(m_OverlayCrossFade.Active()){
            auto blended=m_OverlayCrossFade.Apply(local);
            if(blended.size()==local.size()&&m_AnimationOverlayMask.size()==local.size())
                for(size_t i=0;i<local.size();++i)if(m_AnimationOverlayMask[i])local[i]=blended[i];
        }
        // ApplyBoneLocalPose keeps ancestor corrections and offset matrices in
        // the production hierarchy path. The resulting palette is private to
        // this renderer; shared target samples remain immutable.
        if(!ApplyBoneLocalPose(local))return false;
        auto mixed=std::make_shared<AnimationPose>();mixed->localTransforms=std::move(local);
        mixed->boneMatrices=m_ModelData.boneMatrices;m_AnimationPose=std::move(mixed);m_AnimationOverlayDirty=false;
        return true;
    }
    m_AnimationPose = pose;
    m_AnimationOverlayDirty=false;
    RefreshBoneMatricesAndSkinning(&m_AnimationPose->boneMatrices);
    return true;
}

void ModelRenderer::RefreshCurrentAnimationPose()
{
    const std::vector<glm::mat4>* cachedMatrices =
        m_AnimationPose ? &m_AnimationPose->boneMatrices : nullptr;
    RefreshBoneMatricesAndSkinning(cachedMatrices);
}

void ModelRenderer::UpdateAnimation(float deltaTime) {
    const bool needsPose = AdvanceAnimationState(deltaTime);
    if (needsPose) {
        const auto sampled=SampleCurrentAnimationPose();
        if(sampled&&ApplyAnimationPose(sampled))return;
        if (!sampled) {
            const auto& clips = GetAnimationClips();
            if (m_ModelData.currentClip >= 0 &&
                m_ModelData.currentClip < static_cast<int>(clips.size())) {
                // Legacy animation payloads without AnimationAsset still use
                // the original per-renderer sampling path.
                ModelLoader::SampleAnimation(
                    clips[m_ModelData.currentClip], m_ModelData.animTime,
                    m_MeshData.bones);
            }
        }
    }

    RefreshCurrentAnimationPose();
}

bool ModelRenderer::ApplyBoneLocalPose(const std::vector<glm::mat4>& localTransforms) {
    if (!m_ModelData.hasSkinning || localTransforms.size() != m_MeshData.bones.size()) {
        return false;
    }

    // VMD and other external pose providers must never reuse an animation
    // cache entry from the normal state machine.
    m_AnimationPose.reset();
    for (size_t i = 0; i < m_MeshData.bones.size(); ++i) {
        m_MeshData.bones[i].localTransform = localTransforms[i];
    }

    // 重新计算 globalTransform。骨骼父节点必须先算，根骨骼保留加载阶段的
    // ancestorTransform（例如模型的 Z_UP/Armature 轴修正）。
    std::vector<bool> computed(m_MeshData.bones.size(), false);
    for (size_t pass = 0; pass < m_MeshData.bones.size(); ++pass) {
        bool any = false;
        for (size_t i = 0; i < m_MeshData.bones.size(); ++i) {
            if (computed[i]) continue;
            Bone& bone = m_MeshData.bones[i];
            const int parent = bone.parentIndex;
            const bool validParent = parent >= 0 && parent < (int)m_MeshData.bones.size();
            if (!validParent || computed[(size_t)parent]) {
                bone.globalTransform = validParent
                    ? m_MeshData.bones[(size_t)parent].globalTransform * bone.localTransform
                    : bone.ancestorTransform * bone.localTransform;
                bone.position = glm::vec3(bone.globalTransform[3]);
                bone.rotation = glm::quat_cast(bone.globalTransform);
                computed[i] = true;
                any = true;
            }
        }
        if (!any) break;
    }

    // 若资源存在损坏的父索引环，仍为剩余骨骼保留一个确定姿态，避免把旧帧
    // 的 globalTransform 带入本帧蒙皮。
    for (size_t i = 0; i < m_MeshData.bones.size(); ++i) {
        if (computed[i]) continue;
        Bone& bone = m_MeshData.bones[i];
        bone.globalTransform = bone.ancestorTransform * bone.localTransform;
        bone.position = glm::vec3(bone.globalTransform[3]);
        bone.rotation = glm::quat_cast(bone.globalTransform);
    }

    RefreshBoneMatricesAndSkinning();
    return true;
}

void ModelRenderer::PlayAnimation(int clipIndex, bool loop) {
    const auto& clips = GetAnimationClips();
    if (clips.empty()) return;
    m_AnimationCrossFade.Reset();m_AnimationBlendPaused=false;
    m_AnimationPose.reset();
    m_ModelData.currentClip = glm::clamp(clipIndex, 0, (int)clips.size() - 1);
    m_ModelData.animLoop = loop;
    m_ModelData.animTime = 0.0f;
    m_ModelData.animPlaying = true;
}

void ModelRenderer::CrossFadeAnimation(int clipIndex,bool loop,float seconds){
    const auto displayed=m_AnimationPose;
    PlayAnimation(clipIndex,loop);
    if(displayed&&!displayed->localTransforms.empty())
        m_AnimationCrossFade.Start(displayed->localTransforms,seconds);
}

void ModelRenderer::RequestAnimation(int clipIndex,bool loop,float transitionSeconds,int requestRevision){
    const auto& clips=GetAnimationClips();if(clips.empty())return;
    const int valid=std::clamp(clipIndex,0,int(clips.size())-1);
    if(valid!=m_ModelData.currentClip||requestRevision!=m_AnimationRequestRevision){
        CrossFadeAnimation(valid,loop,transitionSeconds);m_AnimationRequestRevision=requestRevision;
    }else SetAnimationLoop(loop);
}

bool ModelRenderer::SetAnimationOverlay(int clipIndex,float time,float weight,const std::string& rootBone){
    return SetAnimationOverlayBlend(clipIndex,time,weight,rootBone,-1,0,0);
}
bool ModelRenderer::SetAnimationOverlayBlend(int clipIndex,float time,float weight,const std::string& rootBone,
    int secondaryClipIndex,float secondaryTime,float secondaryWeight,float transitionSeconds,int requestRevision){
    time=std::isfinite(time)?std::max(0.f,time):0;
    weight=std::isfinite(weight)?std::clamp(weight,0.f,1.f):0;
    secondaryTime=std::isfinite(secondaryTime)?std::max(0.f,secondaryTime):0;
    secondaryWeight=std::isfinite(secondaryWeight)?std::clamp(secondaryWeight,0.f,1.f):0;
    if(!m_AnimationAsset||secondaryClipIndex<0||secondaryClipIndex>=int(m_AnimationAsset->clips.size())){secondaryClipIndex=-1;secondaryWeight=0;}
    const bool validRequested=m_AnimationAsset&&clipIndex>=0&&clipIndex<int(m_AnimationAsset->clips.size());
    const bool maskChanged=rootBone!=m_AnimationOverlayRoot||
        (validRequested&&m_AnimationOverlayMask.size()!=m_AnimationAsset->bindBones.size());
    const bool layerChanged=clipIndex!=m_AnimationOverlayClip||maskChanged||requestRevision!=m_AnimationOverlayRevision;
    if(layerChanged){
        if(m_AnimationPose&&!m_AnimationPose->localTransforms.empty())m_OverlayCrossFade.Start(m_AnimationPose->localTransforms,transitionSeconds);
        else {std::vector<glm::mat4> displayed;displayed.reserve(m_MeshData.bones.size());for(const auto& bone:m_MeshData.bones)displayed.push_back(bone.localTransform);m_OverlayCrossFade.Start(displayed,transitionSeconds);}
    }
    m_AnimationOverlayRevision=requestRevision;
    m_AnimationOverlayDirty|=clipIndex!=m_AnimationOverlayClip||time!=m_AnimationOverlayTime||
        weight!=m_AnimationOverlayWeight||maskChanged||secondaryClipIndex!=m_AnimationOverlaySecondaryClip||
        secondaryTime!=m_AnimationOverlaySecondaryTime||secondaryWeight!=m_AnimationOverlaySecondaryWeight;
    m_AnimationOverlayClip=clipIndex;m_AnimationOverlayTime=time;m_AnimationOverlayWeight=weight;
    m_AnimationOverlayRoot=rootBone;
    m_AnimationOverlaySecondaryClip=secondaryClipIndex;m_AnimationOverlaySecondaryTime=secondaryTime;m_AnimationOverlaySecondaryWeight=secondaryWeight;
    if(!m_AnimationAsset||clipIndex<0||clipIndex>=int(m_AnimationAsset->clips.size())){
        m_AnimationOverlayReady=false;return clipIndex<0;
    }
    const auto& bones=m_AnimationAsset->bindBones;
    if(maskChanged||m_AnimationOverlayMask.empty()){
        m_AnimationOverlayMask.assign(bones.size(),rootBone.empty()?1:0);
        if(!rootBone.empty()){
            int root=-1;for(size_t i=0;i<bones.size();++i)if(bones[i].name==rootBone){root=int(i);break;}
            if(root>=0)for(size_t i=0;i<bones.size();++i){int current=int(i);
                for(size_t guard=0;guard<bones.size()&&current>=0&&current<int(bones.size());++guard){
                    if(current==root){m_AnimationOverlayMask[i]=1;break;}current=bones[current].parentIndex;}}
        }
    }
    m_AnimationOverlayReady=std::any_of(m_AnimationOverlayMask.begin(),m_AnimationOverlayMask.end(),[](uint8_t value){return value!=0;});
    return m_AnimationOverlayReady;
}

int ModelRenderer::FindAnimationClip(const std::string& name)const{
    const auto& clips=GetAnimationClips();
    for(size_t i=0;i<clips.size();++i)if(clips[i].name==name)return int(i);
    return -1;
}

float ModelRenderer::GetAnimationDuration(int clipIndex)const{
    const auto& clips=GetAnimationClips();
    return clipIndex>=0&&clipIndex<int(clips.size())?clips[clipIndex].duration:0.f;
}

int ModelRenderer::GetAnimationCount() const {
    return (int)GetAnimationClips().size();
}

const char* ModelRenderer::GetAnimationName() const {
    const auto& clips = GetAnimationClips();
    if (clips.empty()) return "";
    const int idx = m_ModelData.currentClip;
    if (idx < 0 || idx >= (int)clips.size()) return "";
    return clips[idx].name.c_str();
}

const std::vector<AnimationClip>& ModelRenderer::GetAnimationClips() const
{
    static const std::vector<AnimationClip> emptyClips;
    return m_AnimationAsset ? m_AnimationAsset->clips : m_MeshData.animations;
}
