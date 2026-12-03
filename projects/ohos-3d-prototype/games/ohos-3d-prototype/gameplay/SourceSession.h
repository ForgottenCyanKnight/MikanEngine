#pragma once
// Logic-only port of gameplay/save_session.inl at source-lock.json's revision.
// The host supplies the existing Store, scene loading and UI drawing.
#include "SourceGameplay.h"
#include <optional>

namespace ohos_port {
struct SourceSession {
    unsigned activeSaveId=0,deleteId=0;
    int page=0;
    bool deleteMode=false,selection=false;

    void Open(saves::Store& store){
        std::sort(store.records.begin(),store.records.end(),[](const saves::Record& a,const saves::Record& b){return a.savedAt>b.savedAt||(a.savedAt==b.savedAt&&a.id>b.id);});
        page=0;deleteMode=false;deleteId=0;selection=true;
    }
    void Close(){selection=false;}
    int PageCount(const saves::Store& store)const{return std::max(1,(int(store.records.size())+2)/3);}
    void PreviousPage(){if(!deleteId&&page>0)--page;}
    void NextPage(const saves::Store& store){if(!deleteId&&page+1<PageCount(store))++page;}
    void ToggleDelete(const saves::Store& store){if(!deleteId&&!store.records.empty())deleteMode=!deleteMode;}
    void CancelDelete(){deleteId=0;}
    const saves::Record* Current(const saves::Store& store)const{
        for(const auto& record:store.records)if(record.id==activeSaveId)return &record;
        return nullptr;
    }
    std::optional<saves::Record> Select(const saves::Store& store,int row){
        const int at=page*3+row;
        if(deleteId||row<0||row>=3||at<0||at>=int(store.records.size()))return std::nullopt;
        const auto record=store.records[at];
        if(deleteMode){deleteId=record.id;return std::nullopt;}
        activeSaveId=record.id;selection=false;return record;
    }
    std::optional<saves::Record> NewGame(saves::Store& store,long long now){
        if(deleteId||deleteMode)return std::nullopt;
        saves::Record fresh;fresh.id=store.NextId();fresh.savedAt=now;
        fresh.x=0;fresh.y=.02f;fresh.z=3;
        if(!store.Put(fresh))return std::nullopt;
        activeSaveId=fresh.id;selection=false;return fresh;
    }
    bool ConfirmDelete(saves::Store& store){
        if(!deleteId||!store.Remove(deleteId))return false;
        if(activeSaveId==deleteId)activeSaveId=0;
        deleteId=0;page=std::min(page,PageCount(store)-1);
        if(store.records.empty())deleteMode=false;
        return true;
    }
    bool SaveCurrent(saves::Store& store,saves::Record record){
        if(!activeSaveId)return false;
        record.id=activeSaveId;return store.Put(std::move(record));
    }
};

// Save points require a live, grounded player at almost the same elevation.
inline int NearSavePoint(Vec3 center,float health,bool grounded,const std::vector<Vec3>& points){
    if(health<=0||!grounded)return -1;
    for(std::size_t i=0;i<points.size();++i){const auto& p=points[i];const float dx=p.x-center.x,dz=p.z-center.z;
        if(dx*dx+dz*dz<=2.25f&&std::abs(p.y-center.y)<.45f)return int(i);
    }
    return -1;
}
inline void CaptureSavePoint(saves::Record& record,Vec3 point){record.x=point.x;record.y=point.y;record.z=point.z;}

// Returns true for a revised course. The host then places the player at the
// new source playerSpawn and leaves the workshop gate closed.
inline bool RestoreCourse(const saves::Record& record,const ParkourCourse& course,gameplay::ParkourProgress& progress){
    progress.checkpoint=course.checkpoints.empty()?0:std::min(std::size_t(record.checkpoint),course.checkpoints.size()-1);
    progress.falls=record.falls;progress.seconds=record.seconds;
    progress.finished=course.enabled&&!course.checkpoints.empty()&&progress.checkpoint+1==course.checkpoints.size();
    progress.rewardClaimed=record.parkourRewardClaimed||progress.finished;
    const bool revised=course.enabled&&record.courseRevision!=course.revision;
    if(revised)progress={};
    return revised;
}
} // namespace ohos_port
