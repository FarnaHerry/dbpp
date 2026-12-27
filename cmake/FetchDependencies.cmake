# Prepare the same source trees for local builds and all desktop CI jobs.
# Keep network access explicit: ordinary CMake configure/build remains offline.
cmake_minimum_required(VERSION 4.4)
find_package(Git REQUIRED)
get_filename_component(vendor "${CMAKE_CURRENT_LIST_DIR}/../third_party" ABSOLUTE)

function(dbpp_checkout name directory revision)
    set(path "${vendor}/${directory}")
    if (NOT EXISTS "${path}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" clone --filter=blob:none --no-checkout --config core.autocrlf=false
                "https://github.com/HuxerUI/${name}.git" "${path}"
                COMMAND_ERROR_IS_FATAL ANY)
    elseif (NOT EXISTS "${path}/.git")
        message(FATAL_ERROR "Refusing to overwrite a local source tree: ${path}")
    else ()
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${path}" rev-parse HEAD
                OUTPUT_VARIABLE head OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
        if (head STREQUAL revision)
            return()
        endif ()
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${path}" status --porcelain
                OUTPUT_VARIABLE changes COMMAND_ERROR_IS_FATAL ANY)
        if (changes)
            message(FATAL_ERROR "Preserve local changes in ${path} before updating ${name}.")
        endif ()
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${path}" fetch --depth=1
                "https://github.com/HuxerUI/${name}.git" "${revision}" COMMAND_ERROR_IS_FATAL ANY)
    endif ()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${path}" checkout --detach "${revision}"
            COMMAND_ERROR_IS_FATAL ANY)
endfunction()

# SDK 0.9.7 plus desktop startup and GTK rendering fixes from FarnaHerry/HuxerUI.
# Ported from a954965f, 60847919 and b586276c.
dbpp_checkout(HuxerUI huxerui 7be80e975e3318e239bf64181d638c5c46a591ff)
if (DBPP_HUXERUI_ONLY)
    return() # WiX packaging consumes only the SDK's CMake scripts.
endif ()
set(patch "${CMAKE_CURRENT_LIST_DIR}/huxerui-desktop.patch")
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${vendor}/huxerui" apply --reverse --check "${patch}"
        ERROR_QUIET RESULT_VARIABLE needs_patch)
if (needs_patch)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${vendor}/huxerui" apply "${patch}"
            COMMAND_ERROR_IS_FATAL ANY)
endif ()

dbpp_checkout(Lib-CodeEditor Lib-CodeEditor a4d140922fb14fe98672b03f4ef5ff3b9496e4f5)
dbpp_checkout(Lib-SQLite Lib-SQLite 6de8e545cf98b4fe1e7158b034b53e8aa9afec78)

# Both Lib-SQLite's private backend and FindSQLite3.cmake read this amalgamation.
set(sqlite "${vendor}/Lib-SQLite/third_party/sqlite")
file(SHA256 "${sqlite}/sqlite3.c" source_hash)
file(SHA256 "${sqlite}/sqlite3.h" header_hash)
if (source_hash STREQUAL "d16663a4682aed21b2e595c68d94758b94c1efba655636093cf18f12b4c1df5a"
        AND header_hash STREQUAL "40f64c4288bb9ec835d5f8926bfcbb610e715af625d4041a4d82beaaa3945ed6")
    return()
endif ()
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${sqlite}" diff --quiet HEAD -- sqlite3.c sqlite3.h
        RESULT_VARIABLE modified)
if (modified)
    message(FATAL_ERROR "Refusing to replace modified SQLite sources in ${sqlite}")
endif ()

string(RANDOM tmp_id)
set(tmp "${sqlite}/dbpp-${tmp_id}")
file(MAKE_DIRECTORY "${tmp}")
set(archive "${tmp}/sqlite-amalgamation-3550000.zip")
file(DOWNLOAD "https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip" "${archive}"
        EXPECTED_HASH SHA3_256=d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214
        TLS_VERIFY ON)
file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${tmp}"
        PATTERNS "sqlite-amalgamation-3550000/sqlite3.[ch]")
foreach (file IN ITEMS sqlite3.c sqlite3.h)
    file(RENAME "${tmp}/sqlite-amalgamation-3550000/${file}" "${sqlite}/${file}")
    file(TOUCH "${sqlite}/${file}")
endforeach ()
file(REMOVE_RECURSE "${tmp}")
