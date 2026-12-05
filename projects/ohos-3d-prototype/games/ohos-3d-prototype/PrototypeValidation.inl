// Included inside Prototype's private section. Opt-in desktop integration
// validation; never changes normal gameplay or Android execution.
void DriveValidation(){
#ifndef __ANDROID__
    const char* reportPath=std::getenv("MIKAN_OHOS_VALIDATE");
    if(!reportPath||!*reportPath)return;
    struct Validation {
        int stage=0,stageFrame=0,firstFrame=0,clicks=0,fallbacks=0,scrolls=0;
        int initialRecords=0,shotAmmo=0,travelAmmo=0,travelReserve=0,falls=0;
        unsigned saveId=0;
        bool started=false,finished=false,passed=true;
        float pausedElapsed=0;
        glm::vec3 pausedFeet{0};
        ohos_port::Vec3 authoredSavePoint{};
        ohos_port::SourceSettings originalSettings;
        Json report={{"scenario","original-prototype-end-to-end"},
            {"sourceCommit","26b899c040728b3ef3fc5af492f3d0b8d270b707"},
            {"checks",Json::array()},{"pointerEvents",Json::array()}};
    };
    static Validation v;
    if(v.finished)return;
    const auto check=[&](const std::string& name,bool passed){
        v.passed=v.passed&&passed;
        v.report["checks"].push_back({{"name",name},{"passed",passed},{"frame",frame}});
    };
    const auto finish=[&](const std::string& reason){
        if(v.finished)return;
        check("native_canvas_required_no_fallback",v.fallbacks==0);
        v.finished=true;v.report["passed"]=v.passed;v.report["reason"]=reason;
        v.report["frames"]=frame-v.firstFrame;v.report["finalStage"]=v.stage;
        v.report["canvas"]={{"clicks",v.clicks},{"fallbacks",v.fallbacks},{"scrollDrags",v.scrolls}};
        const auto feet=player.motor?player.motor->GetPosition():glm::vec3(0);
        v.report["finalState"]={{"area",area},{"health",health},{"gold",gold},{"ammo",pistol.ammo},
            {"reserve",pistol.reserve},{"pistolEquipped",pistol.equipped},{"saveId",session.activeSaveId},
            {"saveCount",saves.records.size()},{"wave",combat.waves.wave},{"checkpointCount",courseDef.checkpoints.size()},
            {"falls",course.falls},{"grounded",player.motor&&player.motor->IsGrounded()},
            {"feet",{feet.x,feet.y,feet.z}}};
        std::ofstream output(reportPath);output<<v.report.dump(2)<<'\n';output.close();
        if(!output)SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,"OHOS validation could not write %s",reportPath);
        SDL_Log("OHOS validation %s: %s",v.passed?"PASS":"FAIL",reportPath);
        SDL_Event quit{};quit.type=SDL_EVENT_QUIT;SDL_PushEvent(&quit);
    };
    const auto step=[&](int stage){v.stage=stage;v.stageFrame=frame;};
    const auto click=[&](const std::string& id,const std::string& action){
        RefreshHud();hud.SyncLayout(display);
        const auto& geometry=hud.Geometry();
        const auto found=std::find_if(geometry.hits.begin(),geometry.hits.end(),[&](const auto& hit){return hit.id==id;});
        const std::size_t before=hud.actions.size();
        bool down=false,up=false;
        if(found!=geometry.hits.end()){
            const auto point=glm::vec2(found->box.cx,found->box.cy);
            auto& canvas=UI::Canvas2D::GetInstance();const auto viewport=canvas.GetViewportSize();
            const UI::CanvasPointerId pointer{0x4f484f53u,std::uint64_t(++v.clicks)};
            canvas.BeginInputFrame();
            down=canvas.UpdatePointer(pointer,point/viewport,UI::CanvasPointerPhase::Down);
            up=canvas.UpdatePointer(pointer,point/viewport,UI::CanvasPointerPhase::Up);
            canvas.EndInputFrame();
        }
        Json queued=Json::array();bool dispatched=false;
        for(std::size_t i=before;i<hud.actions.size();++i){queued.push_back(hud.actions[i]);dispatched|=hud.actions[i]==action;}
        const bool real=found!=geometry.hits.end()&&down&&up&&dispatched;
        check("canvas_click_"+id,real);
        v.report["pointerEvents"].push_back({{"id",id},{"expectedAction",action},{"down",down},{"up",up},{"queued",queued},{"fallback",!dispatched}});
        // Continue testing the gameplay path after an input failure, while
        // retaining a failed assertion and explicit fallback in the report.
        if(!dispatched){hud.actions.resize(before);hud.actions.push_back(action);++v.fallbacks;}
    };
    const auto scrollToSetting=[&](int index){
        RefreshHud();hud.SyncLayout(display);auto& canvas=UI::Canvas2D::GetInstance();
        const auto size=canvas.GetViewportSize();const float m=std::min(size.x,size.y);
        const float target=std::clamp(settings_ui::Layout(index,size.x,size.y,0).cy-size.y*.53f,0.f,settings_ui::MaxScroll(size.x,size.y));
        const float delta=target-settingsScroll;
        if(std::abs(delta)<1)return;
        const auto start=glm::vec2(size.x*.5f-m*.36f,size.y*.82f),end=start-glm::vec2(0,delta);
        const UI::CanvasPointerId pointer{0x4f484f53u,10000u+std::uint64_t(++v.scrolls)};
        const float before=hud.scrollDelta;canvas.BeginInputFrame();
        const bool down=canvas.UpdatePointer(pointer,start/size,UI::CanvasPointerPhase::Down);
        const bool move=canvas.UpdatePointer(pointer,end/size,UI::CanvasPointerPhase::Move);
        const bool up=canvas.UpdatePointer(pointer,end/size,UI::CanvasPointerPhase::Up);canvas.EndInputFrame();
        const bool real=down&&move&&up&&std::abs((hud.scrollDelta-before)-delta)<1;
        check("canvas_scroll_to_setting_"+std::to_string(index),real);
        if(!real){hud.scrollDelta=before+delta;++v.fallbacks;}
    };
    try{
        if(!v.started){
            if(frame<10)return;
            v.started=true;v.firstFrame=frame;v.stageFrame=frame;v.initialRecords=int(saves.records.size());
            const char* isolated=std::getenv("MIKAN_OHOS_SAVE_ROOT");
            check("isolated_save_directory",isolated&&*isolated);
            if(!isolated||!*isolated){finish("MIKAN_OHOS_SAVE_ROOT is required; no save mutation performed");return;}
            check("starts_at_source_main_menu",screen==Screen::Menu&&area=="main"&&loaded);
            click("start","open-saves");step(1);return;
        }
        if(frame-v.firstFrame>205){check("scenario_completed_within_frame_budget",false);finish("validation timeout");return;}
        const int age=frame-v.stageFrame;
        switch(v.stage){
        case 1:
            check("start_opens_save_selection",screen==Screen::SaveSelect&&session.selection);
            click("save3","new-game");step(2);break;
        case 2:
            if(screen!=Screen::Gameplay||pendingLoad||!pendingArea.empty()||loadingFinish){
                if(age>25){check("new_game_loading_completed",false);finish("new game did not finish loading");}break;
            }
            if(!player.motor->IsGrounded()&&age<18)break;
            v.saveId=session.activeSaveId;
            check("new_game_source_defaults",v.saveId>0&&gold==0&&health==100&&pistol.ammo==12&&pistol.reserve==24&&!pistol.equipped&&!sword.drawn);
            check("new_game_persisted_active_slot",session.Current(saves)&&int(saves.records.size())==v.initialRecords+1);
            check("new_game_character_grounded",player.motor->IsGrounded());
            click("inventory","inventory");step(3);break;
        case 3:
            check("inventory_screen_and_pause",screen==Screen::Inventory&&Game::GameManager::GetInstance().IsWorldPaused());
            click("bag0","bag0");step(4);break;
        case 4:
            check("inventory_equips_original_pistol",inventory.HasPistol());
            click("growth","growth-toggle");step(5);break;
        case 5:
            check("growth_screen_opens",screen==Screen::Growth);
            click("growth","growth-toggle");step(6);break;
        case 6:
            check("growth_returns_to_inventory",screen==Screen::Inventory);
            click("close","resume");step(7);break;
        case 7:
            check("inventory_returns_to_gameplay",screen==Screen::Gameplay);
            click("pistol","pistol");step(8);break;
        case 8:
            check("quickbar_draws_equipped_pistol",pistol.equipped&&inventory.HasPistol()&&!sword.drawn);
            v.shotAmmo=pistol.ammo;click("attack","attack");step(9);break;
        case 9:
            if(age==1){
                check("single_canvas_press_fires_one_round",pistol.ammo==v.shotAmmo-1);
                check("authored_save_point_available",!savePoints.empty());
                if(savePoints.empty()){finish("no source save point available");break;}
                v.authoredSavePoint=savePoints.front();
                // Approach the actual save point before using its contextual
                // button. Keep a visible horizontal offset so capture-at-point
                // behavior cannot accidentally pass by saving player position.
                player.motor->Teleport({v.authoredSavePoint.x+.5f,v.authoredSavePoint.y-.96f,v.authoredSavePoint.z});
                SyncActor(player);
            }
            if(age<10)break;
            check("released_attack_does_not_repeat",pistol.ammo==v.shotAmmo-1&&!hud.attackHeld);
            click("interact","interact");step(10);break;
        case 10:{
            const auto* record=session.Current(saves);
            check("save_button_overwrites_active_slot",record&&session.activeSaveId==v.saveId&&int(saves.records.size())==v.initialRecords+1&&record->ammo==pistol.ammo&&record->inventory.HasPistol()&&record->weapon==0);
            const auto current=player.motor->GetPosition()+glm::vec3(0,.96f,0);
            check("save_captures_authored_point_not_player_position",record&&
                std::abs(record->x-v.authoredSavePoint.x)<.00001f&&std::abs(record->y-v.authoredSavePoint.y)<.00001f&&std::abs(record->z-v.authoredSavePoint.z)<.00001f&&
                glm::distance(current,glm::vec3(record->x,record->y,record->z))>.25f);
            click("pause","pause");step(11);break;
        }
        case 11:
            check("gameplay_settings_pauses_world",screen==Screen::Pause&&Game::GameManager::GetInstance().IsWorldPaused());
            v.pausedFeet=player.motor->GetPosition();v.pausedElapsed=elapsed;v.originalSettings=settings;
            click("settings3","settings3");step(12);break;
        case 12:
            check("bloom_setting_changes_renderer",settings.bloom!=v.originalSettings.bloom&&GetGameGraphicsOverrides().bloom==settings.bloom);
            click("settings3","settings3");step(13);break;
        case 13:
            check("bloom_setting_restored",settings.bloom==v.originalSettings.bloom);
            scrollToSetting(5);step(14);break;
        case 14:
            click("settings5","settings5");step(15);break;
        case 15:
            if(age==1)check("opacity_setting_changes",settings.opacityIndex!=v.originalSettings.opacityIndex);
            if(settings.opacityIndex!=v.originalSettings.opacityIndex){click("settings5","settings5");break;}
            check("opacity_setting_restored",settings.UiOpacity()==v.originalSettings.UiOpacity());
            scrollToSetting(8);step(16);break;
        case 16:
            click("settings8","settings8");step(17);break;
        case 17:
            check("fxaa_setting_changes_renderer",settings.fxaa!=v.originalSettings.fxaa&&GetGameGraphicsOverrides().fxaa==settings.fxaa);
            click("settings8","settings8");step(18);break;
        case 18:
            check("settings_restored",settings.fxaa==v.originalSettings.fxaa&&settings.bloom==v.originalSettings.bloom&&settings.opacityIndex==v.originalSettings.opacityIndex);
            if(Rendering::IsRasterFsr2Supported()){
                settings.resolutionIndex=1;ApplySettings();
                scrollToSetting(12);step(25);break;
            }
            check("fsr2_inactive_on_unsupported_device",!g_SwapChain.IsFsr2Active());
            step(29);break;
        case 25:
            click("settings12","settings12");step(26);break;
        case 26:
            if(age<5)break;
            check("fsr2_setting_activates_temporal_pass",settings.fsr2&&g_SwapChain.IsFsr2Active());
            check("fsr2_suspends_fxaa",!g_SwapChain.IsPassEnabled("fxaa"));
            click("settings12","settings12");step(27);break;
        case 27:
            if(age<2)break;
            check("fsr2_setting_restores_fxaa",!settings.fsr2&&!g_SwapChain.IsFsr2Active()&&
                g_SwapChain.IsPassEnabled("fxaa")==v.originalSettings.fxaa);
            settings.resolutionIndex=v.originalSettings.resolutionIndex;ApplySettings();
            step(29);break;
        case 29:
            check("pause_freezes_character_and_game_clock",Game::GameManager::GetInstance().IsWorldPaused()&&glm::distance(player.motor->GetPosition(),v.pausedFeet)<.0001f&&elapsed==v.pausedElapsed);
            click("settings0","settings0");step(19);break;
        case 19:
            check("settings_close_resumes_gameplay",screen==Screen::Gameplay&&!Game::GameManager::GetInstance().IsWorldPaused());
            v.travelAmmo=pistol.ammo;v.travelReserve=pistol.reserve;pendingArea="arena";step(20);break;
        case 20:
            if(area!="arena"||screen!=Screen::Gameplay){if(age>20){check("arena_area_loads",false);finish("arena load failed");}break;}
            check("arena_travel_preserves_inventory_ammo",pistol.equipped&&inventory.HasPistol()&&pistol.ammo==v.travelAmmo&&pistol.reserve==v.travelReserve&&session.activeSaveId==v.saveId);
            check("arena_starts_with_source_countdown",combat.arena&&combat.waves.wave==0&&combat.AliveCount()==0);
            step(21);break;
        case 21:
            if(combat.waves.wave<1){if(age>85){check("first_wave_spawns_on_game_clock",false);finish("first arena wave timeout; use --fixed-dt .05");}break;}
            check("first_wave_has_one_live_physical_actor",combat.waves.wave==1&&combat.AliveCount()==1&&combat.VisibleCount()==1&&combat.enemies[0].health==100&&enemies.size()==4&&enemies[0].motor&&enemies[0].motor->IsReady());
            pendingArea="physics_parkour";step(22);break;
        case 22:
            if(area!="physics_parkour"||screen!=Screen::Gameplay){if(age>20){check("physics_parkour_area_loads",false);finish("parkour load failed");}break;}
            if(!player.motor->IsGrounded()&&age<12)break;
            check("source_physics_course_loaded",courseDef.enabled&&courseDef.checkpoints.size()==7&&workshop.IsEnabled());
            check("source_course_start_grounded",player.motor->IsGrounded());
            if(courseDef.checkpoints.empty()){finish("missing source checkpoints");break;}
            v.falls=course.falls;
            // This is a deliberate below-course placement, not a fake death,
            // damage event, reward or completed checkpoint.
            player.motor->Teleport({courseDef.checkpoints[course.checkpoint].spawn.x,courseDef.fallY-2,courseDef.checkpoints[course.checkpoint].spawn.z});
            step(23);break;
        case 23:{
            const auto point=courseDef.checkpoints[course.checkpoint].spawn;const glm::vec3 feet{point.x,point.y-.96f,point.z};
            check("fall_uses_real_course_respawn",course.falls==v.falls+1&&glm::distance(player.motor->GetPosition(),feet)<.05f&&!course.finished);
            check("fall_resets_source_follow_focus",std::abs(followCamera.follow.x-point.x)<.05f&&std::abs(followCamera.follow.z-point.z)<.05f&&std::abs(followCamera.follow.y-point.y-.72f)<.05f);
            step(24);break;
        }
        case 24:
            if(age<12)break;
            check("respawn_remains_stable_and_grounded",course.falls==v.falls+1&&player.motor->IsGrounded()&&!course.finished);
            check("final_equipment_and_settings_preserved",inventory.HasPistol()&&pistol.equipped&&pistol.ammo==v.travelAmmo&&settings.bloom==v.originalSettings.bloom&&settings.fxaa==v.originalSettings.fxaa&&settings.opacityIndex==v.originalSettings.opacityIndex);
            finish("completed");break;
        default:check("known_validation_stage",false);finish("invalid validation stage");break;
        }
    }catch(const std::exception& failure){check("validation_exception",false);v.report["exception"]=failure.what();finish("exception");}
#endif
}
