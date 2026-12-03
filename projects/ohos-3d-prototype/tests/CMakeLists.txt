# Built only when this public example is selected by the desktop host build.
set(_ohos_hud_dir "${CMAKE_CURRENT_LIST_DIR}/../games/ohos-3d-prototype")
function(mikan_ohos_hud_layout_test target hud_source)
    add_executable(${target} HudLayoutSnapshotTests.cpp "${hud_source}")
    target_include_directories(${target} PRIVATE
        $<TARGET_PROPERTY:Game,INCLUDE_DIRECTORIES> "${_ohos_hud_dir}")
    target_compile_definitions(${target} PRIVATE MIKAN_USE_GAME GLM_ENABLE_EXPERIMENTAL ${JOLT_COMPILE_DEFINITIONS})
    target_link_libraries(${target} PRIVATE Game)
    set_target_properties(${target} PROPERTIES BUILD_RPATH_USE_ORIGIN ON
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endfunction()
mikan_ohos_hud_layout_test(MikanOhosHudLayoutSnapshotTests "${_ohos_hud_dir}/PrototypeHud.cpp")
add_test(NAME ohos_hud_layout_snapshot COMMAND MikanOhosHudLayoutSnapshotTests "${CMAKE_CURRENT_LIST_DIR}/..")
set_tests_properties(ohos_hud_layout_snapshot PROPERTIES TIMEOUT 15)

# Optional negative control: a copied prior HUD source can prove the regression
# without replacing the working tree. It is deliberately not a passing CTest.
if(MIKAN_OHOS_HUD_BASELINE_SOURCE)
    mikan_ohos_hud_layout_test(MikanOhosHudLayoutSnapshotBaseline "${MIKAN_OHOS_HUD_BASELINE_SOURCE}")
endif()
