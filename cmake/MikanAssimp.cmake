# AUTO keeps import support for full/editor builds and omits it for standalone 2D.
set(MIKAN_ENABLE_ASSIMP "AUTO" CACHE STRING "Model import dependency: AUTO, ON, OFF")
set_property(CACHE MIKAN_ENABLE_ASSIMP PROPERTY STRINGS AUTO ON OFF)
set(MIKAN_ASSIMP_ENABLED ON)
if(MIKAN_ENABLE_ASSIMP STREQUAL "AUTO")
    if(EXISTS "${MIKAN_DEPENDENCY_PROJECT}/project.json")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MIKAN_DEPENDENCY_PROJECT}/project.json")
        file(READ "${MIKAN_DEPENDENCY_PROJECT}/project.json" _dependency_manifest)
        string(JSON _profile ERROR_VARIABLE _missing GET "${_dependency_manifest}" runtimeProfile)
        if(NOT _missing AND _profile STREQUAL "2d")
            set(MIKAN_ASSIMP_ENABLED OFF)
        endif()
        string(JSON _assimp ERROR_VARIABLE _missing GET "${_dependency_manifest}" nativeDependencies assimp)
        if(NOT _missing)
            string(JSON _kind TYPE "${_dependency_manifest}" nativeDependencies assimp)
            if(NOT _kind STREQUAL "BOOLEAN")
                message(FATAL_ERROR "nativeDependencies.assimp must be boolean")
            endif()
            set(MIKAN_ASSIMP_ENABLED ${_assimp})
        endif()
    endif()
elseif(MIKAN_ENABLE_ASSIMP STREQUAL "ON" OR MIKAN_ENABLE_ASSIMP STREQUAL "OFF")
    set(MIKAN_ASSIMP_ENABLED ${MIKAN_ENABLE_ASSIMP})
else()
    message(FATAL_ERROR "MIKAN_ENABLE_ASSIMP must be AUTO, ON or OFF")
endif()
set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/../src/Rendering/ModelLoader.cpp"
    PROPERTIES COMPILE_DEFINITIONS "MIKAN_ENABLE_ASSIMP=$<BOOL:${MIKAN_ASSIMP_ENABLED}>")
message(STATUS "Assimp model import: ${MIKAN_ASSIMP_ENABLED}")

# dependencies/ also contains legacy Assimp headers. Prefer the importer header
# set explicitly: mixing that legacy aiBone layout with the current library
# makes mWeights point at mArmature and silently drops every skin influence.
set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../src/Rendering/ModelLoader.cpp"
    APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}/../dependencies/assimp/include")
