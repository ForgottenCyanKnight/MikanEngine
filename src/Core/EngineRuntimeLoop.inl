static bool ProcessVoxelHotbarEvent(const SDL_Event& event, SDL_Window* window, bool& hotbarPress)
{
    const SDL_WindowID windowId = SDL_GetWindowID(window);
    const bool leftButton = (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
        event.button.windowID == windowId && event.button.button == SDL_BUTTON_LEFT;
    if (leftButton) {
        const bool consumedPress = hotbarPress;
        hotbarPress = false;
        if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) return consumedPress;
    }

    if (g_ProjectSelectionPending || !g_EnableVoxelWorld || !g_World || g_IsPaused ||
        (g_RunMode != RunMode::Game && !g_EditorPlayViewActive)) return false;

    if (event.type == SDL_EVENT_KEY_DOWN && event.key.windowID == windowId &&
        !(event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        return UI::VoxelHotbar::SelectKey(event.key.key);
    }

    if (event.type == SDL_EVENT_MOUSE_WHEEL && event.wheel.windowID == windowId && event.wheel.y != 0.0f) {
        if (g_RunMode == RunMode::Editor && !g_InputController.IsMouseCaptured()) {
            const auto uv = Input::GamePointerUv({event.wheel.mouse_x, event.wheel.mouse_y}, window);
            if (uv.x < 0.0f || uv.x >= 1.0f || uv.y < 0.0f || uv.y >= 1.0f) return false;
        }
        const float direction = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
        UI::VoxelHotbar::Scroll(direction * event.wheel.y);
        return true;
    }

    if (leftButton && !g_InputController.IsMouseCaptured()) {
        hotbarPress = UI::VoxelHotbar::SelectAtUv(Input::GamePointerUv({event.button.x, event.button.y}, window));
        return hotbarPress;
    }
    return false;
}

static int RunEngineLoop(SDL_Window* window,
                         ImGui_ImplVulkanH_Window* wd,
                         int w, int h,
                         bool headless,
                         bool headlessNoRender,
                         int headlessFrames,
                         float fixedDeltaSeconds,
                         bool editorActive,
                         bool enableVoxelTouch)
{
    struct CanvasPointerChange {
        UI::CanvasPointerId id;
        glm::vec2 position;
        UI::CanvasPointerPhase phase;
    };
    using PointerPhase = UI::CanvasPointerPhase;
    const auto windowId = SDL_GetWindowID(window);
    auto& canvas = UI::Canvas2D::GetInstance();
    auto& gameplayInput = Input::InputSystem::GetInstance();
    std::vector<CanvasPointerChange> canvasPointerChanges;
    const auto pointerInputEnabled = [&] {
        if (g_ProjectSelectionPending || g_IsPaused ||
            UI::RuntimeSettingsOverlay::GetInstance().IsOpen()) return false;
        if (g_RunMode == RunMode::Game) return true;
#if !defined(__ANDROID__) && !defined(MIKAN_OPENHARMONY)
        return g_EditorPlayViewActive &&
            (!editorActive || !s_editorIsGameRunning || s_editorIsGameRunning()) &&
            (!editorActive || !s_editorIsGamePaused || !s_editorIsGamePaused());
#else
        return false;
#endif
    };
    const auto recordCanvasPointer = [&](UI::CanvasPointerId id, glm::vec2 position, PointerPhase phase) {
        canvasPointerChanges.push_back({id, position, phase});
        if (!pointerInputEnabled()) return;
        const bool touch = id != UI::CanvasPointerId{};
        glm::vec2 uv = position;
        if (!touch || g_RunMode != RunMode::Game) {
            int width = 0, height = 0;
            SDL_GetWindowSize(window, &width, &height);
            uv = Input::GamePointerUv(touch ? position * glm::vec2(width, height) : position, window);
        }
        const auto inputPhase = phase == PointerPhase::Down ? Input::PointerPhase::Down :
            phase == PointerPhase::Up ? Input::PointerPhase::Up :
            phase == PointerPhase::Cancel ? Input::PointerPhase::Cancel : Input::PointerPhase::Move;
        gameplayInput.HandlePointerEvent({touch, id.device, id.contact}, uv, inputPhase);
    };
    auto& coordinator = ECS::Coordinator::GetInstance();
    const auto& manifest = ProjectManager::GetInstance().GetManifest();
    const bool updatePhysics2D = !g_Standalone2DRuntime ||
        (manifest.runtimePhysics2D && Physics2DManager::GetInstance().IsInitialized());
    const bool updateAudio = !g_Standalone2DRuntime || manifest.runtimeAudio;
    uint64_t engineCpuStageProfileFrames = 0;
    double engineCpuStageEventsMs = 0.0;
    double engineCpuStageCameraMs = 0.0;
    double engineCpuStagePhysicsMs = 0.0;
    double engineCpuStageWorldMs = 0.0;
    double engineCpuStageLogicMs = 0.0;
    double engineCpuStageGameplayCameraMs = 0.0;
    double engineCpuStageRenderWorldBuildMs = 0.0;
    double engineCpuStageAnimationMs = 0.0;
    // 主循环
    bool done = false;
    bool hotbarPress = false;
    int frameCount = 0;
    float averageFrameSeconds = 0.0f;
    while (!done)
    {
        if (IsVulkanDeviceLost()) {
            // Preserve the process and capture/debugger context until the user closes it.
            // Poll only quit events: normal UI handlers may touch the failed GPU device.
            SDL_Event lostEvent;
            while (SDL_PollEvent(&lostEvent)) {
                if (lostEvent.type == SDL_EVENT_QUIT ||
                    (lostEvent.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                     lostEvent.window.windowID == SDL_GetWindowID(window))) done = true;
            }
            SDL_Delay(100);
            continue;
        }
        Core::CpuStageTrace iterationTrace("application.iteration");
        static const float lodCameraSmokeSpeed = [] {
            const char* value = std::getenv("MIKAN_RT_LOD_CAMERA_SMOKE");
            return value ? float(std::clamp(std::strtol(value, nullptr, 10), 0L, 8L)) : 0.0f;
        }();
        if(lodCameraSmokeSpeed > 0){
            static ECS::Entity target=ECS::INVALID_ENTITY;static glm::vec3 initial{};
            if(target==ECS::INVALID_ENTITY)for(auto entity:ECS::SceneECS::GetInstance().GetHierarchyEntities())
                if(coordinator.HasComponent<ECS::CameraComponent>(entity)&&coordinator.HasComponent<ECS::TransformComponent>(entity)&&coordinator.GetComponent<ECS::CameraComponent>(entity).isMainCamera){
                    target=entity;initial=coordinator.GetComponent<ECS::TransformComponent>(entity).position;
                    LOGI("[LOD camera smoke] entity=%u; continuous XYZ travel, no scene edits",unsigned(target));break;
                }
            if(target!=ECS::INVALID_ENTITY){auto& transform=coordinator.GetComponent<ECS::TransformComponent>(target);
                const float travelTime=float(frameCount)*lodCameraSmokeSpeed;
                transform.position=initial+glm::vec3(45*std::sin(travelTime*.02f),15*std::sin(travelTime*.01f),45*std::sin(travelTime*.013f));transform.MarkDirty();}
        }
        static const bool transformSmoke=[](){const char* v=std::getenv("MIKAN_RT_TRANSFORM_SMOKE");return v&&v[0]=='1';}();
        if(transformSmoke){
            static ECS::Entity target=ECS::INVALID_ENTITY;
            static glm::vec3 originalPosition{},originalScale{1};static glm::quat originalRotation{1,0,0,0};
            auto& coordinator=ECS::Coordinator::GetInstance();
            if(target==ECS::INVALID_ENTITY){
                for(auto entity:ECS::SceneECS::GetInstance().GetHierarchyEntities())if(coordinator.HasComponent<ECS::VoxModelComponent>(entity)&&coordinator.HasComponent<ECS::TransformComponent>(entity)){
                    target=entity;const auto& tr=coordinator.GetComponent<ECS::TransformComponent>(entity);
                    originalPosition=tr.position;originalRotation=tr.rotation;originalScale=tr.scale;
                    LOGI("[RT transform smoke] entity=%u; translate/rotate/nonuniform-scale; no asset edits",unsigned(target));break;
                }
            }
            if(target!=ECS::INVALID_ENTITY&&frameCount>=120&&frameCount<=660){
                auto& tr=coordinator.GetComponent<ECS::TransformComponent>(target);
                tr.position=originalPosition;tr.rotation=originalRotation;tr.scale=originalScale;
                const float t=std::sin(float(frameCount-120)*.05f);
                const int phase=(frameCount-120)/180;
                if(phase==0)tr.position.x+=t;
                if(phase==1)tr.rotation=glm::quat(glm::vec3(0,t*.03f,0))*originalRotation;
                if(phase==2)tr.scale*=glm::vec3(1+.02f*t,1-.03f*t,1+.04f*t);
                tr.MarkDirty();
                if((frameCount-120)%180==0)LOGI("[RT transform smoke] frame=%d phase=%d",frameCount,phase);
            }
            if(frameCount==720){SDL_Event quit{};quit.type=SDL_EVENT_QUIT;SDL_PushEvent(&quit);}
        }
        // Opt-in regression sequence: use the same shared setters and mode
        // edge handling as the editor, without depending on mouse coordinates.
        static const bool qualityModeSmoke=[](){const char* v=std::getenv("MIKAN_RT_QUALITY_MODE_SMOKE");return v&&v[0]=='1';}();
        if(qualityModeSmoke){
            using namespace mikan::rt;
            bool changed=true;
            switch(frameCount){
            case 60:g_RunMode=RunMode::Game;break;
            case 120:g_RunMode=RunMode::Editor;break;
            case 180:SetNeeQualityTier(NeeQualityTier::Performance);break;
            case 240:g_RunMode=RunMode::Game;break;
            case 300:g_RunMode=RunMode::Editor;break;
            case 360:SetNeeQualityTier(NeeQualityTier::Balanced);break;
            case 420:g_RunMode=RunMode::Game;break;
            case 480:g_RunMode=RunMode::Editor;break;
            case 540:SetRestirPathTracing(true);SetNeeQualityTier(NeeQualityTier::Performance);break;
            case 600:g_RunMode=RunMode::Game;break;
            case 660:g_RunMode=RunMode::Editor;break;
            case 720:SetNeeQualityTier(NeeQualityTier::Balanced);break;
            case 780:g_RunMode=RunMode::Game;break;
            case 840:{SDL_Event quit{};quit.type=SDL_EVENT_QUIT;SDL_PushEvent(&quit);break;}
            default:changed=false;break;
            }
            if(changed)LOGI("[RT quality mode smoke] frame=%d mode=%s tier=%u restir=%u",frameCount,g_RunMode==RunMode::Game?"game":"editor",uint32_t(GetNeeQualityTier()),unsigned(GetRestirPathTracing()));
        }
        { Core::CpuStageTrace beginTrace("application.begin_frame");
        Core::DlssFG::BeginFrame(uint32_t(frameCount),g_RunMode==RunMode::Game); }
        const bool engineCpuProfileEnabled = IsEngineCpuProfileEnabled();
        const auto engineFrameStart = engineCpuProfileEnabled
            ? EngineCpuProfileClock::now()
            : EngineCpuProfileClock::time_point{};
        auto currentTime = std::chrono::high_resolution_clock::now();
        const float frameSeconds = std::chrono::duration<float>(currentTime - g_LastTime).count();
        float deltaTime = frameSeconds;
        g_LastTime = currentTime;
        if (headless) deltaTime = fixedDeltaSeconds;
        const auto& videoCapture = Core::ScreenshotCapture::GetInstance();
        // Warm up temporal rendering at the authored first pose; the first
        // encoded frame is t=0, every later frame advances exactly 1/outputFPS.
        if (videoCapture.IsVideo() && frameCount <= videoCapture.VideoWarmup()) deltaTime = 0.0f;
        // Animation keeps elapsed time even when the physics step is clamped below.
        const float mmdElapsedSeconds = deltaTime;
        // 限制单帧最大步长（100ms = ~10fps 下限）：
        // 调试断点、窗口最小化、驱动卡顿都会产生大 deltaTime，直接传给 Jolt 可能积分出爆炸的力/位移。
        // 超过上限时丢帧（逻辑少推进而不是一次性补巨大步长），保持物理稳定。
        if (deltaTime > 0.1f) deltaTime = 0.1f;

        // Smooth actual frame duration before converting to FPS. Simulation may use a fixed or clamped step.
        if (frameCount > 0 && frameSeconds > 0.0f) {
            averageFrameSeconds = averageFrameSeconds > 0.0f
                ? averageFrameSeconds * 0.9f + frameSeconds * 0.1f : frameSeconds;
            g_FPS = 1.0f / averageFrameSeconds;
        }

#ifdef __ANDROID__
        // 仅在性能诊断开启时采样 native 内存并输出日志。
        if (engineCpuProfileEnabled && frameCount > 0 && (frameCount % 120) == 0) {
            long residentKb = 0;
            std::ifstream statusFile("/proc/self/status");
            std::string statusLine;
            while (std::getline(statusFile, statusLine)) {
                if (statusLine.rfind("VmRSS:", 0) == 0) {
                    std::sscanf(statusLine.c_str(), "VmRSS: %ld kB", &residentKb);
                    break;
                }
            }
            LOGI("[Runtime] frame=%d fps=%.1f dt=%.2fms native_rss=%ldKB",
                 frameCount, g_FPS, deltaTime * 1000.0f, residentKb);
        }
#endif

        const auto engineCpuEventsStart = engineCpuProfileEnabled
            ? EngineCpuProfileClock::now()
            : EngineCpuProfileClock::time_point{};
        SDL_Event event;
        Input::ClearGamePointerEdges();
        canvasPointerChanges.clear();
        if (!pointerInputEnabled()) gameplayInput.CancelPointers();
        const bool voxelTouch = enableVoxelTouch && g_World && !g_ProjectSelectionPending &&
            g_RunMode == RunMode::Game;
        g_InputController.SetVoxelTouchEnabled(voxelTouch);
        if (voxelTouch && g_IsPaused) g_InputController.CancelVoxelTouch();
        while (SDL_PollEvent(&event))
        {
            // 调试：打印所有事件类型
            #ifdef __ANDROID__
            if (event.type >= SDL_EVENT_FIRST && event.type <= SDL_EVENT_LAST) {
                LOGD("[SDL Event] Type: %u, Timestamp: %llu", event.type, event.common.timestamp);
                if (event.type == SDL_EVENT_WINDOW_RESIZED || 
                    event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
                    event.type == SDL_EVENT_WINDOW_SHOWN ||
                    event.type == SDL_EVENT_WINDOW_HIDDEN ||
                    event.type == SDL_EVENT_WINDOW_MINIMIZED ||
                    event.type == SDL_EVENT_WINDOW_RESTORED) {
                    LOGI("[SDL Window Event] WindowID: %u, Data1: %d, Data2: %d", 
                           event.window.windowID, event.window.data1, event.window.data2);
                }
            }
            #endif

            if (voxelTouch) {
                // SDL may emit a synthetic mouse event for a real finger. A touch already
                // has its own gesture and must never start the desktop left-button action.
                if ((event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which == SDL_TOUCH_MOUSEID) ||
                    ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                     event.button.which == SDL_TOUCH_MOUSEID)) continue;
                if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST || event.type == SDL_EVENT_WINDOW_HIDDEN ||
                    event.type == SDL_EVENT_WINDOW_MINIMIZED) {
                    g_InputController.CancelVoxelTouch();
                }
            }
            
            // Dear ImGui 1.92 保留了基础 Tab 遍历，即使关闭 NavEnableKeyboard 也会
            // 产生焦点蓝框。只过滤发给 ImGui 的 Tab，下面的引擎/游戏输入仍能收到它。
            const bool isTabEvent =
                (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
                event.key.key == SDLK_TAB;
            if (editorActive && !isTabEvent)
                ImGui_ImplSDL3_ProcessEvent(&event);
            // 运行时设置页是项目清单的可选能力，不属于引擎默认 UI。
            // 默认项目不消费这组输入；第三人称原型通过 project.json 显式开启。
            const bool runtimeSettingsEnabled =
                (g_RunMode == RunMode::Game) && UI::RuntimeSettingsOverlay::IsEnabledForGame();
            if (!runtimeSettingsEnabled &&
                UI::RuntimeSettingsOverlay::GetInstance().IsOpen()) {
                UI::RuntimeSettingsOverlay::GetInstance().SetOpen(false);
            }
            const bool settingsConsumed =
                runtimeSettingsEnabled &&
                UI::RuntimeSettingsOverlay::GetInstance().ProcessEvent(event);
            const bool voxelFinger = voxelTouch && event.type >= SDL_EVENT_FINGER_FIRST &&
                event.type <= SDL_EVENT_FINGER_LAST;
            bool touchConsumed = false;
            if (voxelFinger) {
                const bool settingsOpen = runtimeSettingsEnabled && UI::RuntimeSettingsOverlay::GetInstance().IsOpen();
                if (settingsConsumed || settingsOpen || g_IsPaused || event.tfinger.touchID == SDL_MOUSE_TOUCHID ||
                    (event.tfinger.windowID != 0 && event.tfinger.windowID != SDL_GetWindowID(window))) {
                    touchConsumed = true;
                    if (settingsOpen) g_InputController.CancelVoxelTouch();
                } else if (event.type == SDL_EVENT_FINGER_DOWN) {
                    touchConsumed = UI::VoxelHotbar::SelectAtUv({event.tfinger.x, event.tfinger.y});
                }
            }
            const bool uiConsumed = settingsConsumed || touchConsumed || ProcessVoxelHotbarEvent(event, window, hotbarPress);
            if (!uiConsumed && pointerInputEnabled() && event.type == SDL_EVENT_MOUSE_WHEEL &&
                event.wheel.windowID == windowId) {
                const auto uv = Input::GamePointerUv({event.wheel.mouse_x, event.wheel.mouse_y}, window);
                if (uv.x >= 0.0f && uv.x <= 1.0f && uv.y >= 0.0f && uv.y <= 1.0f) {
                    const float direction = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
                    gameplayInput.HandleScrollEvent(direction * glm::vec2(event.wheel.x, event.wheel.y));
                }
            }
            if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
                event.key.windowID == windowId &&
                (event.type == SDL_EVENT_KEY_UP || (!uiConsumed && !g_ProjectSelectionPending && !g_IsPaused))) {
                Input::InputSystem::GetInstance().HandleKeyboardEvent(event.key);
            }
            const bool mouseButton = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                                     event.type == SDL_EVENT_MOUSE_BUTTON_UP;
            if (!uiConsumed && !g_ProjectSelectionPending &&
                mouseButton) {
                Input::RecordGamePointerEdge(event.button, window);
            }
            if (event.type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
                ((event.type == SDL_EVENT_WINDOW_FOCUS_LOST || event.type == SDL_EVENT_WINDOW_HIDDEN ||
                  event.type == SDL_EVENT_WINDOW_MINIMIZED) && event.window.windowID == windowId)) {
                canvas.CancelPointers();
                canvasPointerChanges.clear();
                gameplayInput.CancelPointers();
            }
            if (!g_ProjectSelectionPending && !g_IsPaused) {
                // SDL also emits a synthetic mouse event for the first finger.
                // The gameplay Canvas receives the original contact exactly once.
                if (mouseButton && event.button.windowID == windowId && event.button.button == SDL_BUTTON_LEFT &&
                    event.button.which != SDL_TOUCH_MOUSEID && (!uiConsumed || !event.button.down)) {
                    recordCanvasPointer({}, {event.button.x, event.button.y},
                        event.button.down ? PointerPhase::Down : PointerPhase::Up);
                } else if (!uiConsumed && event.type == SDL_EVENT_MOUSE_MOTION &&
                           event.motion.windowID == windowId && event.motion.which != SDL_TOUCH_MOUSEID) {
                    recordCanvasPointer({}, {event.motion.x, event.motion.y}, PointerPhase::Move);
                } else if (event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE && event.window.windowID == windowId) {
                    recordCanvasPointer({}, {-1.0f, -1.0f}, PointerPhase::Cancel);
                } else if (!voxelFinger && event.type >= SDL_EVENT_FINGER_FIRST && event.type <= SDL_EVENT_FINGER_LAST &&
                           (event.tfinger.windowID == windowId || event.tfinger.windowID == 0) &&
                           event.tfinger.touchID != SDL_MOUSE_TOUCHID) {
                    const auto phase = event.type == SDL_EVENT_FINGER_DOWN ? PointerPhase::Down :
                        event.type == SDL_EVENT_FINGER_UP ? PointerPhase::Up :
                        event.type == SDL_EVENT_FINGER_CANCELED ? PointerPhase::Cancel : PointerPhase::Move;
                    if (!uiConsumed || phase == PointerPhase::Up || phase == PointerPhase::Cancel) {
                        recordCanvasPointer({event.tfinger.touchID, event.tfinger.fingerID},
                                            {event.tfinger.x, event.tfinger.y}, phase);
                    }
                }
            }
            if (!uiConsumed && !g_ProjectSelectionPending && !g_Standalone2DRuntime)
                g_InputController.ProcessInput(event, g_Camera, deltaTime);
            // 键盘事件转发给当前游戏模块(引擎不感知具体游戏)
            if (!uiConsumed && event.type == SDL_EVENT_KEY_DOWN) {
                // F 键: 切换游戏画面 FPS 显示(全局,菜单提示中有说明)
                if (event.key.key == SDLK_F) {
                    g_ShowFPS = !g_ShowFPS;
                    LOGI("FPS display %s", g_ShowFPS ? "on" : "off");
                }
                // T 键: 切换 2D 碰撞体线框调试显示(物理排错)
                if (event.key.key == SDLK_T && updatePhysics2D) {
                    g_ShowPhysics2DDebug = !g_ShowPhysics2DDebug;
                    LOGI("Physics2D debug %s", g_ShowPhysics2DDebug ? "on" : "off");
                }
                // F12：抓取下一帧最终 Swapchain 画面，供 AI/人工视觉检查。
                if (event.key.key == SDLK_F12) {
                    Core::ScreenshotCapture::GetInstance().Request();
                }
                if (auto* gm = Game::GameManager::GetInstance().GetCurrent()) {
                    gm->OnKey(event.key.key);
                }
            }
            if (event.type == SDL_EVENT_QUIT)
            {
                done = true;
                g_IsPaused = true; // 立即暂停渲染
                break; // 立即跳出事件循环
            }
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window))
            {
                done = true;
                g_IsPaused = true; // 立即暂停渲染
                break; // 立即跳出事件循环
            }
            #ifndef __ANDROID__
            if (event.type == SDL_EVENT_WINDOW_RESIZED && event.window.windowID == SDL_GetWindowID(window))
            {
                g_SwapChainRebuild = true;
            }
            #endif
            #ifdef MIKAN_OPENHARMONY
            if (event.type == SDL_EVENT_WINDOW_MINIMIZED || event.type == SDL_EVENT_WINDOW_HIDDEN) {
                g_InputController.CancelVoxelTouch();
                g_IsPaused = true;
            } else if (event.type == SDL_EVENT_WINDOW_RESTORED || event.type == SDL_EVENT_WINDOW_SHOWN) {
                g_IsPaused = false;
            } else if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED &&
                       event.window.windowID == SDL_GetWindowID(window)) {
                g_SwapChainRebuild = true;
            }
            #endif
            #ifdef __ANDROID__
            // 处理 Android 特有的事件
            if (event.type == SDL_EVENT_WINDOW_MINIMIZED || event.type == SDL_EVENT_WINDOW_HIDDEN ||
                event.type == SDL_EVENT_WILL_ENTER_BACKGROUND)
            {
                g_IsPaused = true; // 窗口最小化或隐藏时暂停渲染
                AudioManager::GetInstance().SetSuspended(true);
                LOGI("[Android] App backgrounded or window hidden - pausing render");
            }
            if (event.type == SDL_EVENT_WINDOW_SHOWN || event.type == SDL_EVENT_WINDOW_RESTORED ||
                event.type == SDL_EVENT_DID_ENTER_FOREGROUND)
            {
                g_IsPaused = false; // 窗口显示或恢复时恢复渲染
                AudioManager::GetInstance().SetSuspended(false);
                LOGI("[Android] App foregrounded or window shown - resuming render");
                
                // Android 从后台恢复时，即使没有 RESIZED 事件，也需要重建 surface
                // 因为 surface 可能已经被系统销毁并重新创建
                g_SwapChainRebuild = true;
                LOGI("[Android] Marking swapchain for rebuild on resume");
            }
            // Android 上 Surface 重建时也需要重建 swapchain
            if (event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
            {
                g_SwapChainRebuild = true;
                LOGI("[Android] Surface changed - rebuilding swapchain (size: %dx%d)", event.window.data1, event.window.data2);
            }
            #endif
        }
        const double engineCpuEventsMs = engineCpuProfileEnabled
            ? std::chrono::duration<double, std::milli>(
                EngineCpuProfileClock::now() - engineCpuEventsStart).count()
            : 0.0;

        // 检查是否需要退出
        if (done)
        {
            break; // 立即跳出主循环
        }

        const auto engineCpuCameraStart = engineCpuProfileEnabled
            ? EngineCpuProfileClock::now()
            : EngineCpuProfileClock::time_point{};
        // 项目管理器阶段不再接收游戏输入，也不推进旧项目的相机。
        if (!g_ProjectSelectionPending && !g_Standalone2DRuntime) {
            // 处理游戏模式/编辑器模式切换
            g_InputController.ProcessModeToggle();

            if (g_RunMode == RunMode::Game) {
                g_InputController.UpdateSceneCamera(deltaTime);
            } else if (g_EditorPlayViewActive) {
                // 播放 + 游戏视图前台激活：WASD 切到游戏内场景相机
                // （isMainCamera 实体，相机跟随脚本经 UpdateSceneCamera 让位保持优先）。
                g_InputController.UpdateSceneCamera(deltaTime);
            } else if (g_ShowSceneView) {
                // 场景视图激活（前台标签或分屏同显）：编辑场景相机（原行为）。
                // 游戏未播放时即使游戏视图同屏可见，也优先编辑相机。
                g_InputController.Update(g_Camera, deltaTime);
                g_Camera.Update(deltaTime);
            }
            // 其余（游戏视图前台且未播放）：无输入——编辑相机冻结，
            // 游戏相机保持场景摆放位置不被移动。
        }
        const double engineCpuCameraMs = engineCpuProfileEnabled
            ? std::chrono::duration<double, std::milli>(
                EngineCpuProfileClock::now() - engineCpuCameraStart).count()
            : 0.0;
        
        // 更新物理系统
        const auto engineCpuPhysicsStart = engineCpuProfileEnabled
            ? EngineCpuProfileClock::now()
            : EngineCpuProfileClock::time_point{};
        bool gameRunning = !g_ProjectSelectionPending;
        bool gamePaused = false;
#ifdef MIKAN_DESKTOP_EDITOR
        if (!g_ProjectSelectionPending && editorActive && s_editorIsGameRunning) gameRunning = s_editorIsGameRunning();
        if (!g_ProjectSelectionPending && editorActive && s_editorIsGamePaused) gamePaused = s_editorIsGamePaused();
#endif

        // 播放/暂停/停止状态接入游戏模块: 检测状态边沿, 区分"停止"与"暂停"
        {
            // s_wasGameRunning 跟踪工具栏的原始运行位，而不是
            // gameRunning && !gamePaused。否则从暂停状态点击停止时，
            // 上一帧会被误记为 false，停止回调和场景恢复都会被跳过。
            static bool s_wasGameRunning = false;
            static bool s_wasPaused = false;
            auto* gm = Game::GameManager::GetInstance().GetCurrent();
            if (!s_wasGameRunning && gameRunning) {
                if (editorActive) {
                    CaptureEditorPlaySnapshot();
                }
                if (gm) gm->OnGameStart();            // 播放: 进入运行态
            } else if (s_wasGameRunning && !gameRunning) {
                if (gm) {
                    if(editorActive)if(auto* authoring=dynamic_cast<Game::IEditorGameModule*>(gm))authoring->OnEditorStop();
                    gm->OnGameStop();
                }                                    // 停止: 先通知游戏清理运行时状态
                if (editorActive) {
                    RestoreEditorPlaySnapshot();      // 停止: 恢复播放前场景
                    s_editorPlaySnapshot.clear();
                    s_editorPlaySnapshotValid = false;
                }
            } else if (s_wasGameRunning && !s_wasPaused && gamePaused) {
                if (gm) gm->OnGamePause();            // 暂停: 只冻结时间,不重置
            } else if (s_wasGameRunning && s_wasPaused && !gamePaused) {
                if (gm) gm->OnGameResume();           // 恢复
            }
            s_wasGameRunning = gameRunning;
            s_wasPaused = gamePaused;
        }

        // 自动快照：只在"可编辑"状态推进计时——编辑器模式 + 项目已加载 + 未播放。
        // 快照写引擎根 out/autosave/，绝不覆盖项目场景文件（见 AutosaveService.h）。
        // 放在播放/停止状态边沿处理之后，停止时的场景恢复已完成，不会快照到运行态。
        if (editorActive) {
            const bool editableScene =
                !g_ProjectSelectionPending && g_RunMode == RunMode::Editor && !gameRunning;
            AutosaveService::GetInstance().Tick(deltaTime, editableScene);
        }

        if (!g_ProjectSelectionPending && !g_IsPaused && gameRunning && !gamePaused &&
            !Game::GameManager::GetInstance().IsWorldPaused()) {
            if (g_PhysicsSystemPtr) {
                // 玩家控制器只写入动态刚体速度/朝向，再由下面的 Jolt Step
                // 统一处理地形接触和 Transform 回写。
                coordinator.GetSystem<ECS::PlayerControllerSystem>()->Update(deltaTime);
                g_PhysicsSystemPtr->Update(deltaTime, g_Camera.Position);
            }
            // 2D 物理(Box2D): 仅运行态(工具栏播放)步进, 暂停/停止冻结
            if (updatePhysics2D) {
                auto& physics2D = Physics2DSystem::GetInstance();
                if (g_Standalone2DRuntime) physics2D.UpdateFixed(deltaTime);
                else physics2D.Update(deltaTime);
            }
        } else if (updatePhysics2D) {
            Physics2DManager::GetInstance().ClearHitEvents();
        }
        const double engineCpuPhysicsMs = engineCpuProfileEnabled
            ? std::chrono::duration<double, std::milli>(
                EngineCpuProfileClock::now() - engineCpuPhysicsStart).count()
            : 0.0;
        
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)
        {
            SDL_Delay(10);
            continue;
        }
        
        // Android 平台：每次渲染前检查 surface 是否有效
        #ifdef __ANDROID__
        if (g_MainWindowData.Surface == VK_NULL_HANDLE || g_MainWindowData.Swapchain == VK_NULL_HANDLE) {
            LOGI("[Android] Surface or Swapchain is null, rebuilding...");
            g_SwapChainRebuild = true;
        }
        #endif

        if (g_SwapChainRebuild)
        {
            #ifdef __ANDROID__
            if (g_IsPaused) {
                SDL_Delay(10);
                continue;
            }
            #endif
            int new_width, new_height;
            SDL_GetWindowSize(window, &new_width, &new_height);
            
            // 如果尺寸为 0，跳过重建
            if (new_width == 0 || new_height == 0)
            {
                LOGI("[Android] Window size is 0, skipping rebuild");
                g_SwapChainRebuild = false;
                SDL_Delay(10);
                continue;
            }

            LOGI("[Android] Starting swapchain rebuild process...");
            
            #if defined(__ANDROID__)
            const bool replaceSurface = true;
            #else
            const bool replaceSurface = std::getenv("MIKAN_TEST_RECREATE_SURFACE") != nullptr;
            #endif
            if (replaceSurface) {
                if (g_MainWindowData.Surface != VK_NULL_HANDLE) {
                    // Retire all swapchain images before releasing their surface.
                    // A resumed Android window can supply a different native surface.
                    Core::ResetPresentationImage();
                    const auto retireResult = Core::WaitForDeviceIdle(g_Device);
                    check_vk_result(retireResult);
                    if (retireResult != VK_SUCCESS) continue;
                    ResetFrameLoopSynchronizationState();
                    // These framebuffers reference the retiring swapchain views.
                    for (auto fb : g_CompositeFramebuffers)
                        if (fb) vkDestroyFramebuffer(g_Device, fb, g_Allocator);
                    g_CompositeFramebuffers.clear();
                    ImGui_ImplVulkanH_DestroyWindow(g_Instance, g_Device, &g_MainWindowData, g_Allocator);
                    vkDestroySurfaceKHR(g_Instance, g_MainWindowData.Surface, g_Allocator);
                    g_MainWindowData.Surface = VK_NULL_HANDLE;
                }

                // 创建新的 surface
                LOGI("[Android] Creating new Vulkan surface");
                VkSurfaceKHR newSurface = VK_NULL_HANDLE;
                #ifdef __ANDROID__
                const bool createdSurface = CreateAndroidVulkanSurface(window, g_Instance, g_Allocator, &newSurface);
                #else
                const bool createdSurface = SDL_Vulkan_CreateSurface(window, g_Instance, g_Allocator, &newSurface);
                #endif
                if (!createdSurface) {
                    LOGE("[Android] Failed to create Vulkan surface!");
                    SDL_Delay(100);
                    continue;
                }
                g_MainWindowData.Surface = newSurface;
                LOGI("[Android] New surface created successfully, handle: %p", (void*)newSurface);
            } else {
                // 其他平台：仅在 surface 为空时创建
                if (g_MainWindowData.Surface == VK_NULL_HANDLE) {
                    LOGI("[Platform] Surface is null, creating new surface...");
                    VkSurfaceKHR newSurface;
                    if (!SDL_Vulkan_CreateSurface(window, g_Instance, g_Allocator, &newSurface)) {
                        LOGE("[Platform] Failed to create Vulkan surface!");
                        g_SwapChainRebuild = false;
                        SDL_Delay(100);
                        continue;
                    }
                    g_MainWindowData.Surface = newSurface;
                    LOGI("[Platform] New surface created successfully");
                }
            }
            
            // RecreateSwapChain 已经处理了渲染目标的重建和描述符集更新
            ::RecreateSwapChain(new_width, new_height);
            
            g_SwapChainRebuild = false;
            LOGI("[Android] Swapchain rebuild completed");
        }

        // 编辑器帧：全部 UI（ImGui/窗口/Gizmo）由 Editor.dll 提供。
        // 游戏模式（RunMode::Game）同样要走编辑器帧：Editor.dll 在该分支下只绘制
        // "控制面板"浮窗（含模式/垂直同步/全屏开关），它是切换回编辑器模式的入口，
        // 必须保留；其余编辑器窗口由 EditorDllApi 按运行模式自行跳过。
        ImDrawData* draw_data = nullptr;
        double editorUiMs = 0.0;
        bool editorUiActive = false;
#ifdef MIKAN_DESKTOP_EDITOR
        editorUiActive = editorActive;
        const auto editorUiStart = engineCpuProfileEnabled
            ? EngineCpuProfileClock::now()
            : EngineCpuProfileClock::time_point{};
        if (editorUiActive && s_editorRenderFrame) {
            Core::CpuStageTrace editorTrace("editor.ui");
            // 每帧同步渲染目标描述符（resize 重建后 descriptor 会变化）
            // 用"显示附件"（合成 subpass 输出）——SceneView/GameView 面板显示 fullscreen.frag 后处理结果
            if (s_editorSetSceneViewDesc) s_editorSetSceneViewDesc(g_SceneRenderTarget.GetDisplayDescriptorSet());
            if (s_editorSetGameViewDesc) s_editorSetGameViewDesc(g_GameRenderTarget.GetDisplayDescriptorSet());
            s_editorRenderFrame();
        }
        if (engineCpuProfileEnabled && editorUiActive && s_editorRenderFrame) {
            editorUiMs = std::chrono::duration<double, std::milli>(
                EngineCpuProfileClock::now() - editorUiStart).count();
        }
        if (editorUiActive) {
            draw_data = ImGui::GetDrawData();
        }
#endif

        // Profiling-only view override. The editor's active dock tab normally
        // decides which offscreen target is rendered; automated CPU/GPU
        // comparisons need a deterministic way to select one without mouse
        // input. It is gated by MIKAN_CPU_PROFILE and has no effect normally.
        if (engineCpuProfileEnabled) {
            const char* profileView = std::getenv("MIKAN_PROFILE_VIEW");
            if (profileView && std::strcmp(profileView, "scene") == 0) {
                g_ShowSceneView = true;
                g_ShowGameView = false;
            } else if (profileView && std::strcmp(profileView, "game") == 0) {
                g_ShowSceneView = false;
                g_ShowGameView = true;
            } else if (profileView && std::strcmp(profileView, "both") == 0) {
                g_ShowSceneView = true;
                g_ShowGameView = true;
            }
        }

        // 只有编辑器模式依赖 draw_data 判断最小化；独立游戏模式始终渲染
        const bool is_minimized = (editorUiActive &&
            (!draw_data || draw_data->DisplaySize.x <= 0.0f || draw_data->DisplaySize.y <= 0.0f));
        if (!is_minimized && !g_IsPaused)
        {
            // 项目管理器仍需要提交交换链帧；这里只跳过旧项目的逻辑更新，
            // 由 FrameRender 内部的管理器 pass 清屏并绘制项目管理器 UI。
            if (g_ProjectSelectionPending) {
                if (!headlessNoRender) {
                    Core::RenderDocCapture::GetInstance().BeforeFramePresent(frameCount + 1);
                    const auto engineRenderStart = engineCpuProfileEnabled
                        ? EngineCpuProfileClock::now()
                        : EngineCpuProfileClock::time_point{};
                    ::FrameRender(wd, draw_data, glm::mat4(1.0f), glm::mat4(1.0f));
                    const auto engineAfterRender = engineCpuProfileEnabled
                        ? EngineCpuProfileClock::now()
                        : EngineCpuProfileClock::time_point{};
                    ::FramePresent(wd);
                    const auto engineAfterPresent = engineCpuProfileEnabled
                        ? EngineCpuProfileClock::now()
                        : EngineCpuProfileClock::time_point{};
                    if (engineCpuProfileEnabled) {
                        RecordEngineCpuProfile(engineFrameStart, engineRenderStart,
                                               engineAfterRender, engineAfterPresent,
                                               editorUiMs);
                    }
                }
                ++frameCount;
                if (headless && headlessFrames > 0 && frameCount >= headlessFrames) {
                    done = true;
                }
                continue;
            }

            glm::mat4 view(1.0f), proj(1.0f);
            if (!g_Standalone2DRuntime) {
                view = g_Camera.GetViewMatrix();
                // 场景/G-Buffer 使用内部工作尺寸，窗口只负责承载链末输出。
                // 保持 1920x1080 的投影比例，避免窗口高度 1040 反过来改变
                // 深度重建、GTAO 和最终画面的相机几何关系。
                const float renderWidth = g_SceneRenderTarget.GetWidth() > 0
                    ? static_cast<float>(g_SceneRenderTarget.GetWidth())
                    : static_cast<float>(wd->Width);
                const float renderHeight = g_SceneRenderTarget.GetHeight() > 0
                    ? static_cast<float>(g_SceneRenderTarget.GetHeight())
                    : static_cast<float>(wd->Height);
                proj = glm::perspective(glm::radians(g_Camera.FieldOfView),
                    renderWidth / std::max(renderHeight, 1.0f),
                    EngineConfig::NEAR_PLANE, g_Camera.FarPlane);
                proj[1][1] *= -1;
            }

            ImVec4 clear_color = ImVec4(0.1f, 0.1f, 0.1f, 1.00f);
            wd->ClearValue.color.float32[0] = clear_color.x * clear_color.w;
            wd->ClearValue.color.float32[1] = clear_color.y * clear_color.w;
            wd->ClearValue.color.float32[2] = clear_color.z * clear_color.w;
            wd->ClearValue.color.float32[3] = clear_color.w;
            
            // Android 平台：渲染前检查 surface 状态
            #ifdef __ANDROID__
            if (wd->Surface == VK_NULL_HANDLE || wd->Swapchain == VK_NULL_HANDLE) {
                LOGI("[Android] Render: Surface/Swapchain invalid, triggering rebuild");
                g_SwapChainRebuild = true;
                continue; // 跳过本次渲染，下一帧会重建
            }
            #endif
            
            const auto engineCpuWorldStart = engineCpuProfileEnabled
                ? EngineCpuProfileClock::now()
                : EngineCpuProfileClock::time_point{};
            // 更新体素世界（chunk 生成/网格重建，从 OpenGL 版迁移）
            if (g_EnableVoxelWorld && g_WorldSystemPtr) {
                // 世界生成中心 + 视锥：优先游戏主相机（与 model 渲染的剔除基准一致），fallback 到编辑器相机
                glm::vec3 worldCamPos = g_Camera.Position;
                glm::mat4 worldView = view, worldProj = proj;
                {
                    glm::mat4 wv, wp;
                    glm::vec3 wcp;
                    float aspect = (float)g_GameRenderTarget.GetWidth() / (float)g_GameRenderTarget.GetHeight();
                    if (g_SceneRenderer.GetMainCameraMatrices(aspect, wv, wp, wcp)) {
                        worldCamPos = wcp;
                        worldView = wv;
                        worldProj = wp;
                    }
                }
                auto worldFrustum = AABBUtils::ExtractFrustumPlanes(worldProj * worldView, -10.0f);
                g_WorldSystemPtr->Update(deltaTime, worldCamPos, worldFrustum);

                // 方块交互（从 OpenGL 版迁移）：游戏模式下左键破坏 / 右键放置
                if (g_World && !gamePaused &&
                    (g_RunMode == RunMode::Game || (gameRunning && g_EditorPlayViewActive))) {
                    // 活动相机（游戏模式优先场景主相机）
                    glm::vec3 camPos = g_Camera.Position;
                    glm::vec3 camFront = g_Camera.Front;
                    {
                        glm::mat4 wv, wp;
                        glm::vec3 wcp;
                        float aspect = (float)g_GameRenderTarget.GetWidth() / (float)g_GameRenderTarget.GetHeight();
                        if (g_SceneRenderer.GetMainCameraMatrices(aspect, wv, wp, wcp)) {
                            camPos = wcp;
                            camFront = -glm::vec3(wv[0][2], wv[1][2], wv[2][2]);
                        }
                    }
                    World::HitResult hit = g_World->RayCast(camPos, camFront, 10.0f);
                    const int handBlockId = g_HandBlockId; // 手持方块类型（物品栏选中格写入；默认 3=草方块）
                    g_InputController.HandleBlockInteraction(*g_World, handBlockId, hit, deltaTime);
                }
            }
            const double engineCpuWorldMs = engineCpuProfileEnabled
                ? std::chrono::duration<double, std::milli>(
                    EngineCpuProfileClock::now() - engineCpuWorldStart).count()
                : 0.0;

            // ===== 2D Canvas 交互更新（无按钮时仅命中测试，无副作用）=====
            const auto engineCpuLogicStart = engineCpuProfileEnabled
                ? EngineCpuProfileClock::now()
                : EngineCpuProfileClock::time_point{};
            {
                // 引擎标准输入: 快照本帧键盘/鼠标状态(游戏经 InputSystem 查询动作)
                if (!gameRunning || gamePaused || !pointerInputEnabled()) gameplayInput.CancelPointers();
                Input::InputSystem::GetInstance().Update();
                // Cinemachine 风格 2D 智能相机: 计算 Camera2DComponent.center(跟随/阻尼/前视/边界/震动)
                auto& camera2D = Camera2DSystem::GetInstance();
                const bool windowGameView = g_RunMode == RunMode::Game;
                const uint32_t viewportWidth = windowGameView ? wd->Width : g_GameRenderTarget.GetWidth();
                const uint32_t viewportHeight = windowGameView ? wd->Height : g_GameRenderTarget.GetHeight();
                if (viewportWidth && viewportHeight) canvas.SetViewport(viewportWidth, viewportHeight);
                camera2D.SetViewport(viewportWidth, viewportHeight);
                camera2D.Update(deltaTime);
                // 2D 世界层相机:场景树 Camera2DComponent 驱动(无组件默认)
                canvas.SyncCameraFromScene();
                int windowWidth = 0, windowHeight = 0;
                SDL_GetWindowSize(window, &windowWidth, &windowHeight);
                const glm::vec2 windowSize(windowWidth, windowHeight);
                SDL_Rect safe{};
                if (windowGameView && windowWidth > 0 && windowHeight > 0 &&
                    SDL_GetWindowSafeArea(window, &safe) && safe.w > 0 && safe.h > 0) {
                    const glm::vec2 min(safe.x, safe.y);
                    canvas.SetSafeArea(min / windowSize, (min + glm::vec2(safe.w, safe.h)) / windowSize);
                } else {
                    canvas.SetSafeArea(glm::vec2(0.0f), glm::vec2(1.0f));
                }
                if (gameRunning && !gamePaused && (windowGameView || g_EditorPlayViewActive) &&
                    !UI::RuntimeSettingsOverlay::GetInstance().IsOpen()) {
                    canvas.BeginInputFrame();
                    for (const auto& pointer : canvasPointerChanges) {
                        const bool touch = pointer.id != UI::CanvasPointerId{};
                        const auto uv = touch && windowGameView ? pointer.position :
                            Input::GamePointerUv(touch ? pointer.position * windowSize : pointer.position, window);
                        canvas.UpdatePointer(pointer.id, uv, pointer.phase);
                    }
                    if (!windowGameView) {
                        canvas.UpdatePointer({}, g_EditorGamePointerUv, PointerPhase::Move);
                    }
                    canvas.EndInputFrame();
                } else {
                    canvas.CancelPointers();
                }
                UI::TweenSystem::GetInstance().Update(deltaTime);
                // 2D 精灵帧动画(序2): 推进帧号写回 Sprite2D.uv0/uv1
                SpriteAnimatorSystem::GetInstance().Update(deltaTime);
                // 音频源组件驱动（场景树 AudioSourceComponent → AudioManager）
                if (updateAudio) {
                    ECS::AudioSourceSystem::GetInstance().Update(deltaTime);
                }
                // 游戏模块: 始终执行回调(开始后即需响应的逻辑, 如玩家控制/相机)
                if (auto* gm = Game::GameManager::GetInstance().GetCurrent()) {
                    if (editorActive) {
                        if (auto* authoring = dynamic_cast<Game::IEditorGameModule*>(gm))
                            authoring->OnEditorUpdate(deltaTime,gameRunning,gamePaused);
                        else gm->OnAlwaysUpdate(deltaTime);
                    } else gm->OnAlwaysUpdate(deltaTime);
                }
                // 游戏模块: 逻辑更新仅在运行态(播放且未暂停)时调用
                if (gameRunning && !gamePaused) {
                    // 脚本组件（Unity 式玩法挂载）先于游戏模块更新
                    ECS::ScriptSystem::GetInstance().Update(deltaTime);
                    if (auto* gm = Game::GameManager::GetInstance().GetCurrent()) {
                        gm->OnUpdate(deltaTime);
                    }
                    // 粒子属于游戏逻辑阶段：每帧只模拟一次，多个视口渲染只读取
                    // 同一份实例快照，避免编辑器 SceneView/GameView 各自推进生命周期。
                    if (!g_Standalone2DRuntime) {
                        ParticleSystem::GetInstance().Update(deltaTime);
                    }
                }
            }
            const double engineCpuLogicMs = engineCpuProfileEnabled
                ? std::chrono::duration<double, std::milli>(
                    EngineCpuProfileClock::now() - engineCpuLogicStart).count()
                : 0.0;

            // 基础 3D 第三人称轨道相机: 保持原有的 UI/脚本更新时序，
            // 在玩法更新后写回主相机 Transform。玩家脚本读取的是上一帧已
            // 完成的相机姿态，但方向仍然完全来自相机前向，不使用世界固定轴。
            // 编辑器播放时 g_RunMode 仍可能保持 Editor，但 gameRunning 已经表示真正的播放态；
            // 这里必须按实际运行态更新，否则 GameView 中鼠标/滚轮输入永远不会到达第三人称系统。
#ifdef MIKAN_DESKTOP_EDITOR
            const bool gameplayRunning =
                (g_RunMode == RunMode::Game && !gamePaused) ||
                (editorActive && s_editorIsGameRunning && gameRunning && !gamePaused);
#else
            const bool gameplayRunning = (g_RunMode == RunMode::Game && !gamePaused);
#endif
            const auto engineCpuGameplayCameraStart = engineCpuProfileEnabled
                ? EngineCpuProfileClock::now()
                : EngineCpuProfileClock::time_point{};
            if (gameplayRunning && !g_Standalone2DRuntime) {
                ThirdPersonCameraSystem::GetInstance().Update(deltaTime);
                // VMD 相机覆盖第三人称轨道相机对同一 Transform 的写入；
                // PMX VMD 也在这里应用，确保相机/模型都在本帧 FrameRender 前完成。
                ECS::VmdSystem::GetInstance().Update(mmdElapsedSeconds);
            }
            const double engineCpuGameplayCameraMs = engineCpuProfileEnabled
                ? std::chrono::duration<double, std::milli>(
                    EngineCpuProfileClock::now() - engineCpuGameplayCameraStart).count()
                : 0.0;

            // Capture the post-gameplay state once and finalize its derived
            // render lists on the persistent worker. BeginRenderFrame waits
            // for completion before shadows, SceneView, GameView, UI and
            // particles read the published snapshot.
            const auto engineCpuRenderWorldBuildStart = engineCpuProfileEnabled
                ? EngineCpuProfileClock::now()
                : EngineCpuProfileClock::time_point{};
            g_SceneRenderer.BeginRenderWorldBuild();
            const double engineCpuRenderWorldBuildMs = engineCpuProfileEnabled
                ? std::chrono::duration<double, std::milli>(
                    EngineCpuProfileClock::now() - engineCpuRenderWorldBuildStart).count()
                : 0.0;

            // Normal skeletal animation consumes the just-published snapshot.
            // VMD model poses were applied immediately above; the renderer skips
            // those per-entity keys so the external VMD pose remains authoritative.
            const auto engineCpuAnimationStart = engineCpuProfileEnabled
                ? EngineCpuProfileClock::now()
                : EngineCpuProfileClock::time_point{};
            if (gameRunning && !gamePaused && !g_Standalone2DRuntime) {
                g_SceneRenderer.UpdateModelAnimations(deltaTime);
            }
            const double engineCpuAnimationMs = engineCpuProfileEnabled
                ? std::chrono::duration<double, std::milli>(
                    EngineCpuProfileClock::now() - engineCpuAnimationStart).count()
                : 0.0;

            if (engineCpuProfileEnabled && Core::RuntimeDiagnosticsEnabled()) {
                Core::RecordRuntimeCpuStage("cpu.physics",engineCpuPhysicsMs);
                Core::RecordRuntimeCpuStage("cpu.world",engineCpuWorldMs);
                Core::RecordRuntimeCpuStage("cpu.logic",engineCpuLogicMs);
                Core::RecordRuntimeCpuStage("cpu.snapshot",engineCpuRenderWorldBuildMs);
                Core::RecordRuntimeCpuStage("cpu.animation",engineCpuAnimationMs);
            }
            if (IsEngineCpuProfileEnvironmentEnabled()) {
                ++engineCpuStageProfileFrames;
                engineCpuStageEventsMs += engineCpuEventsMs;
                engineCpuStageCameraMs += engineCpuCameraMs;
                engineCpuStagePhysicsMs += engineCpuPhysicsMs;
                engineCpuStageWorldMs += engineCpuWorldMs;
                engineCpuStageLogicMs += engineCpuLogicMs;
                engineCpuStageGameplayCameraMs += engineCpuGameplayCameraMs;
                engineCpuStageRenderWorldBuildMs += engineCpuRenderWorldBuildMs;
                engineCpuStageAnimationMs += engineCpuAnimationMs;
                if ((engineCpuStageProfileFrames % 60u) == 0u) {
                    const double invFrames = 1.0 /
                        static_cast<double>(engineCpuStageProfileFrames);
                    LOGI("[EngineMain][CPU][Stages] frames=%llu ""events_ms=%.3f camera_ms=%.3f physics_ms=%.3f ""world_ms=%.3f logic_ms=%.3f gameplay_camera_ms=%.3f ""renderworld_build_ms=%.3f animation_ms=%.3f",
                           static_cast<unsigned long long>(engineCpuStageProfileFrames),
                           engineCpuStageEventsMs * invFrames,
                           engineCpuStageCameraMs * invFrames,
                           engineCpuStagePhysicsMs * invFrames,
                           engineCpuStageWorldMs * invFrames,
                           engineCpuStageLogicMs * invFrames,
                           engineCpuStageGameplayCameraMs * invFrames,
                           engineCpuStageRenderWorldBuildMs * invFrames,
                           engineCpuStageAnimationMs * invFrames);
                }
            }

            if (!headlessNoRender) {
                Core::RenderDocCapture::GetInstance().BeforeFramePresent(frameCount + 1);
                const auto engineRenderStart = engineCpuProfileEnabled
                    ? EngineCpuProfileClock::now()
                    : EngineCpuProfileClock::time_point{};
                ::FrameRender(wd, draw_data, view, proj, deltaTime);
                const auto engineAfterRender = engineCpuProfileEnabled
                    ? EngineCpuProfileClock::now()
                    : EngineCpuProfileClock::time_point{};
                ::FramePresent(wd);
                Core::ProjectLoadProgress::Get().Finish();
                const auto engineAfterPresent = engineCpuProfileEnabled
                    ? EngineCpuProfileClock::now()
                    : EngineCpuProfileClock::time_point{};
                if (engineCpuProfileEnabled) {
                    RecordEngineCpuProfile(engineFrameStart, engineRenderStart,
                                           engineAfterRender, engineAfterPresent,
                                           editorUiMs);
                }
            }

            // 所有运行模式都维护帧计数；headless 还用它判断自动退出。
            frameCount++;
            if (videoCapture.IsVideo() && videoCapture.HasError()) {
                LOGE("[Video] capture failed; stopping export");
                done = true;
            }

            // ===== headless: 固定逻辑帧数后自动退出 =====
            if (headless) {
                if (headlessFrames > 0 && frameCount >= headlessFrames) {
                    LOGI("[Headless] Reached frame limit (%d), exiting", headlessFrames);
                    done = true;
                }
            }
        }
    }

    return frameCount;
}
