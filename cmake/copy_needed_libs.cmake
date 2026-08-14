# copy_needed_libs.cmake — Bundle a built binary's resolved runtime deps.
#
# Runs `ldd` on TARGET_BIN and copies whatever each name in NAME_PATTERNS
# (comma-separated "avcodec,avutil,..." — matched against "lib<pattern>.so*")
# resolves to on THIS machine into DEST_DIR, under the exact SONAME filename
# ldd reports (e.g. libavcodec.so.62). Used for runtime deps that must be
# bundled to survive a system package upgrading its SONAME (see FFmpeg
# bundling in CMakeLists.txt) rather than deps we control via find_package.
#
# Usage: cmake -DTARGET_BIN=<path> -DDEST_DIR=<path> -DNAME_PATTERNS=<csv> -P copy_needed_libs.cmake

if(NOT TARGET_BIN OR NOT DEST_DIR OR NOT NAME_PATTERNS)
    message(FATAL_ERROR "copy_needed_libs.cmake requires TARGET_BIN, DEST_DIR, NAME_PATTERNS")
endif()

find_program(LDD_EXECUTABLE ldd)
if(NOT LDD_EXECUTABLE)
    message(WARNING "copy_needed_libs: ldd not found — nothing bundled from ${NAME_PATTERNS}")
    return()
endif()

execute_process(
    COMMAND "${LDD_EXECUTABLE}" "${TARGET_BIN}"
    OUTPUT_VARIABLE _ldd_out
    RESULT_VARIABLE _ldd_rc
)
if(NOT _ldd_rc EQUAL 0)
    message(WARNING "copy_needed_libs: ldd failed on ${TARGET_BIN} (rc=${_ldd_rc})")
    return()
endif()

string(REPLACE "," ";" _patterns "${NAME_PATTERNS}")
string(REPLACE "\n" ";" _ldd_lines "${_ldd_out}")

file(MAKE_DIRECTORY "${DEST_DIR}")

foreach(_line ${_ldd_lines})
    foreach(_pat ${_patterns})
        if(_line MATCHES "lib${_pat}\\.so[.0-9]* => ([^ ]+) ")
            set(_src "${CMAKE_MATCH_1}")
            if(EXISTS "${_src}")
                get_filename_component(_name "${_src}" NAME)
                file(COPY "${_src}" DESTINATION "${DEST_DIR}")
                message(STATUS "copy_needed_libs: bundled ${_name} (from ${_src})")
            else()
                message(WARNING "copy_needed_libs: ldd resolved lib${_pat} to missing path ${_src}")
            endif()
        endif()
    endforeach()
endforeach()
