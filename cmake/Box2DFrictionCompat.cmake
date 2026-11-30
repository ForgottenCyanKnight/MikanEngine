include_guard(GLOBAL)
set(_mikan_box2d_friction_module_file "${CMAKE_CURRENT_LIST_FILE}")

# A small Box2D 3.0 material callback backport, staged entirely in the build tree.
# Updating the dependency requires reviewing/rebasing the patch and these hashes.
# Usage: mikan_box2d_friction_sources(ROOT SOURCES PRIVATE_INCLUDE_DIRECTORY)
function(mikan_box2d_friction_sources project_root out_sources out_include)
    get_filename_component(root "${project_root}" ABSOLUTE)
    set(dependency "${root}/dependencies/box2d")
    set(patch "${root}/patches/box2d-friction-callback.patch")
    set(compat_header "${root}/include/Core/Box2DFrictionCompat.h")
    set(expected_world_h c1568ba67cbe90677b709b094a3f07b4363f85c0612086e8d697330e82843301)
    set(expected_world_c f51ad3e0e25e1bf42d38cc944990260df4aecdb03c7c220fe50113ac4365b9c9)
    set(expected_contact_c 849452e5e269559df68f7f02daffd64ae0e68babe1db11c58c0f6e8632e21778)
    foreach(name world.h world.c contact.c)
        file(READ "${dependency}/src/${name}" original)
        string(REPLACE "\r\n" "\n" normalized "${original}")
        string(SHA256 actual "${normalized}")
        string(REPLACE "." "_" key "${name}")
        if(NOT actual STREQUAL expected_${key})
            message(FATAL_ERROR "Box2D friction backport needs review: ${name} is not the pinned 3.0 source (${actual})")
        endif()
    endforeach()

    file(GLOB_RECURSE upstream CONFIGURE_DEPENDS
        "${dependency}/src/*.c" "${dependency}/src/*.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        ${upstream} "${patch}" "${compat_header}")
    set(fingerprint "")
    foreach(path IN LISTS upstream)
        file(SHA256 "${path}" hash)
        string(APPEND fingerprint "${path}:${hash}\n")
    endforeach()
    foreach(path "${patch}" "${compat_header}" "${_mikan_box2d_friction_module_file}")
        file(SHA256 "${path}" hash)
        string(APPEND fingerprint "${path}:${hash}\n")
    endforeach()
    string(SHA256 fingerprint "${fingerprint}")
    set(stage "${CMAKE_CURRENT_BINARY_DIR}/mikan-box2d-friction")
    set(stamp "${stage}/source.sha256")
    set(previous "")
    if(EXISTS "${stamp}")
        file(READ "${stamp}" previous)
    endif()
    if(NOT previous STREQUAL fingerprint)
        find_package(Git REQUIRED)
        file(REMOVE_RECURSE "${stage}")
        file(MAKE_DIRECTORY "${stage}")
        file(COPY "${dependency}/src" DESTINATION "${stage}")
        # Git's text checkout policy may use CRLF on Windows. Normalize only
        # staged patch targets; never rewrite dependency working-tree files.
        foreach(name world.h world.c contact.c)
            file(READ "${stage}/src/${name}" original)
            string(REPLACE "\r\n" "\n" normalized "${original}")
            file(WRITE "${stage}/src/${name}" "${normalized}")
        endforeach()
        # Existing Windows clones may also have a CRLF patch from an earlier
        # checkout. Its context must use the same line endings as staged sources.
        file(READ "${patch}" original_patch)
        string(REPLACE "\r\n" "\n" normalized_patch "${original_patch}")
        set(staged_patch "${stage}/backport.patch")
        file(WRITE "${staged_patch}" "${normalized_patch}")
        configure_file("${compat_header}" "${stage}/src/mikan_friction_compat.h" COPYONLY)
        # Apply as an ordinary directory, outside Git's repository discovery.
        # Otherwise `git apply` can silently skip ignored build-tree paths
        # while returning success, even with --unsafe-paths.
        get_filename_component(git_ceiling "${CMAKE_CURRENT_BINARY_DIR}" REALPATH)
        set(isolated_git "${CMAKE_COMMAND}" -E env
            --unset=GIT_DIR --unset=GIT_WORK_TREE --unset=GIT_INDEX_FILE
            --unset=GIT_COMMON_DIR "GIT_CEILING_DIRECTORIES=${git_ceiling}"
            "${GIT_EXECUTABLE}")
        execute_process(COMMAND ${isolated_git} apply "${staged_patch}"
            WORKING_DIRECTORY "${stage}"
            RESULT_VARIABLE result ERROR_VARIABLE error)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "Could not apply the Box2D friction backport: ${error}")
        endif()
        execute_process(COMMAND ${isolated_git} apply --reverse --check "${staged_patch}"
            WORKING_DIRECTORY "${stage}"
            RESULT_VARIABLE result ERROR_VARIABLE error)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "Box2D friction backport failed verification: ${error}")
        endif()
        foreach(name world.c world.h contact.c)
            file(READ "${stage}/src/${name}" staged)
            if(name STREQUAL "world.c")
                set(marker "bool mikan_b2World_SetFrictionCallback(")
            elseif(name STREQUAL "world.h")
                set(marker "MikanBox2DFrictionCallback* mikanFrictionCallback;")
            else()
                set(marker "contactSim->friction = b2MikanMixFriction(")
            endif()
            string(FIND "${staged}" "${marker}" found)
            if(found LESS 0)
                message(FATAL_ERROR "Box2D friction backport was skipped: ${name} lacks ${marker}")
            endif()
        endforeach()
        file(WRITE "${stamp}" "${fingerprint}")
    endif()
    file(GLOB_RECURSE sources "${stage}/src/*.c")
    set(${out_sources} "${sources}" PARENT_SCOPE)
    set(${out_include} "${stage}/src" PARENT_SCOPE)
endfunction()
