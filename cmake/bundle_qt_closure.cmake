# bundle_qt_closure.cmake — Make the deployed tree self-contained w.r.t. Qt.
#
# Runs `ldd` (with LD_LIBRARY_PATH=DEST_DIR, as viewcam.sh does at runtime) on
# TARGET_BIN and every .so under DEPLOY_DIR (plugins/, qml/, lib/), and copies
# any libQt6*.so.6 that still resolves OUTSIDE DEST_DIR into it. Repeats until
# nothing new is found, since each newly bundled lib can pull in more.
#
# Why: the bundled platform/QML plugins link against Qt modules we never list
# by hand (QuickControls2, QuickLayouts, WaylandClient, XcbQpa, ...). Any that
# aren't bundled resolve to the SYSTEM Qt, and the moment the distro upgrades
# Qt (e.g. 6.11 -> 6.12) they fail with "version `Qt_6.12' not found":
# missing platform plugin -> qFatal at startup; missing QML plugin -> black
# window. Qt modules require an exact-version match with the bundled QtCore.
#
# Usage: cmake -DTARGET_BIN=<path> -DDEPLOY_DIR=<path> -DDEST_DIR=<path> -P bundle_qt_closure.cmake

if(NOT TARGET_BIN OR NOT DEPLOY_DIR OR NOT DEST_DIR)
    message(FATAL_ERROR "bundle_qt_closure.cmake requires TARGET_BIN, DEPLOY_DIR, DEST_DIR")
endif()

find_program(LDD_EXECUTABLE ldd)
if(NOT LDD_EXECUTABLE)
    message(WARNING "bundle_qt_closure: ldd not found — Qt closure NOT bundled")
    return()
endif()

file(MAKE_DIRECTORY "${DEST_DIR}")
get_filename_component(_dest_real "${DEST_DIR}" REALPATH)

foreach(_pass RANGE 1 10)
    file(GLOB_RECURSE _sos LIST_DIRECTORIES false "${DEPLOY_DIR}/*.so" "${DEPLOY_DIR}/*.so.*")
    set(_found "")
    foreach(_f "${TARGET_BIN}" ${_sos})
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E env "LD_LIBRARY_PATH=${DEST_DIR}"
                    "${LDD_EXECUTABLE}" "${_f}"
            OUTPUT_VARIABLE _ldd_out
            ERROR_QUIET
        )
        string(REPLACE "\n" ";" _ldd_lines "${_ldd_out}")
        foreach(_line ${_ldd_lines})
            if(_line MATCHES "(libQt6[^ ]*\\.so[.0-9]*) => ([^ ]+) ")
                set(_name "${CMAKE_MATCH_1}")
                get_filename_component(_dir "${CMAKE_MATCH_2}" DIRECTORY)
                get_filename_component(_dir "${_dir}" REALPATH)
                if(NOT _dir STREQUAL _dest_real)
                    list(APPEND _found "${_name}|${CMAKE_MATCH_2}")
                endif()
            endif()
        endforeach()
    endforeach()

    list(REMOVE_DUPLICATES _found)
    if(NOT _found)
        message(STATUS "bundle_qt_closure: Qt closure complete (pass ${_pass})")
        return()
    endif()

    foreach(_entry ${_found})
        string(REPLACE "|" ";" _parts "${_entry}")
        list(GET _parts 0 _name)
        list(GET _parts 1 _src)
        # Copy the real file under its SONAME (the system path is a symlink chain).
        get_filename_component(_src_real "${_src}" REALPATH)
        execute_process(COMMAND "${CMAKE_COMMAND}" -E copy "${_src_real}" "${DEST_DIR}/${_name}")
        message(STATUS "bundle_qt_closure: bundled ${_name} (from ${_src_real})")
    endforeach()
endforeach()

message(WARNING "bundle_qt_closure: still resolving system Qt libs after 10 passes")
