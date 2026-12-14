#
# RPiLEDConfig - daemon
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the Apache License, Version 2.0 - see LICENSE
#
# One version for the whole tree. The daemon's project() version is the package's; the
# app's app.json and LLMS.yaml's project version must say the same, or a package would ship
# a project map, and the store an app, that name another release.
#
#   cmake -DRPILEDCONFIG_VERSION=0.1.0 -DRPILEDCONFIG_REPO_ROOT=/path/to/rpiledconfig -P check_version.cmake
#
# Without RPILEDCONFIG_VERSION the version is read from daemon/CMakeLists.txt, so the
# script runs on its own too. daemon/CMakeLists.txt includes it, so every configuration
# checks, and the package build runs it before anything is compiled.

# Included, the project's own cmake_minimum_required and policies stand.
if(CMAKE_SCRIPT_MODE_FILE)
    cmake_minimum_required(VERSION 3.24)
endif()

if(NOT RPILEDCONFIG_REPO_ROOT)
    get_filename_component(RPILEDCONFIG_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
endif()

if(NOT RPILEDCONFIG_VERSION)
    file(READ "${RPILEDCONFIG_REPO_ROOT}/daemon/CMakeLists.txt" RPILEDCONFIG_CMAKELISTS)
    if(NOT RPILEDCONFIG_CMAKELISTS MATCHES "project\\(rpiledconfig VERSION ([0-9]+\\.[0-9]+\\.[0-9]+)")
        message(FATAL_ERROR "No project(rpiledconfig VERSION x.y.z) in daemon/CMakeLists.txt")
    endif()
    set(RPILEDCONFIG_VERSION "${CMAKE_MATCH_1}")
endif()

set(RPILEDCONFIG_VERSION_ERRORS "")

function(rpiledconfig_expect what found)
    if(NOT found STREQUAL RPILEDCONFIG_VERSION)
        set(RPILEDCONFIG_VERSION_ERRORS "${RPILEDCONFIG_VERSION_ERRORS}\n  ${what} says \"${found}\"" PARENT_SCOPE)
    endif()
endfunction()

# Expo keeps the version under "expo" in app.json; a plain top-level "version" is taken
# too, for an app.json that is not Expo's shape.
if(EXISTS "${RPILEDCONFIG_REPO_ROOT}/app/app.json")
    file(READ "${RPILEDCONFIG_REPO_ROOT}/app/app.json" RPILEDCONFIG_APP_JSON)
    string(JSON RPILEDCONFIG_APP_VERSION ERROR_VARIABLE RPILEDCONFIG_JSON_ERROR GET "${RPILEDCONFIG_APP_JSON}" expo version)
    if(RPILEDCONFIG_JSON_ERROR)
        string(JSON RPILEDCONFIG_APP_VERSION ERROR_VARIABLE RPILEDCONFIG_JSON_ERROR GET "${RPILEDCONFIG_APP_JSON}" version)
    endif()
    if(RPILEDCONFIG_JSON_ERROR)
        set(RPILEDCONFIG_APP_VERSION "(unreadable: ${RPILEDCONFIG_JSON_ERROR})")
    endif()
    rpiledconfig_expect("app/app.json" "${RPILEDCONFIG_APP_VERSION}")
else()
    rpiledconfig_expect("app/app.json" "(no such file)")
endif()

# LLMS.yaml's project version is the first key "version" indented two spaces, under project:;
# a dependency's version is indented further and is not matched.
file(STRINGS "${RPILEDCONFIG_REPO_ROOT}/LLMS.yaml" RPILEDCONFIG_LLMS_LINE REGEX "^  version: \"[0-9]+\\.[0-9]+\\.[0-9]+\"" LIMIT_COUNT 1)
if(RPILEDCONFIG_LLMS_LINE MATCHES "^  version: \"([0-9]+\\.[0-9]+\\.[0-9]+)\"")
    rpiledconfig_expect("LLMS.yaml" "${CMAKE_MATCH_1}")
else()
    rpiledconfig_expect("LLMS.yaml" "(no project version line)")
endif()

if(RPILEDCONFIG_VERSION_ERRORS)
    message(FATAL_ERROR "The version is ${RPILEDCONFIG_VERSION} (daemon/CMakeLists.txt), but:${RPILEDCONFIG_VERSION_ERRORS}")
endif()

message(STATUS "Version ${RPILEDCONFIG_VERSION}: daemon, app and LLMS.yaml agree")
