cmake_minimum_required(VERSION 3.20)
project(Facet LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(NOT DEFINED FACET_VERSION)
    set(FACET_VERSION "0.4.0-beta.1")
endif()
option(FACET_PLAYTEST "Build a local loader with updates and payload pruning disabled, and a dll that samples game stalls, times the game's UI work and counts page faults per hitch" OFF)
option(FACET_BASELINE "Build a dll that only measures frames: no signatures, no game hooks and the game's allocator left alone, to compare against" OFF)
# the self-test lives in tools/, which the public export leaves out; playtest builds get it whenever it is there
set(FACET_SELFTEST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tools/selftest/dll)
if(FACET_PLAYTEST AND EXISTS ${FACET_SELFTEST_DIR}/SelfTest.cpp)
    set(FACET_SELFTEST_DEFAULT ON)
else()
    set(FACET_SELFTEST_DEFAULT OFF)
endif()
option(FACET_SELFTEST "Build a dll that writes an internal self-test report per game version (signatures, hooks, modules and what the offsets read in a world); never for players" ${FACET_SELFTEST_DEFAULT})
if(FACET_SELFTEST AND NOT EXISTS ${FACET_SELFTEST_DIR}/SelfTest.cpp)
    message(FATAL_ERROR "FACET_SELFTEST needs tools/selftest/dll, which only the private repository has")
endif()
option(FACET_SHOTS "Build a dll for Wine screenshots: every module usable and, under tools/cross.sh shots, a timed walk through the menu that rewrites config.json; never for players" OFF)
if(CMAKE_CXX_FLAGS MATCHES "FACET_SHOTS")
    set(FACET_SHOTS ON)
endif()
# 0.3.13-module11 to module13 went out with the walk inside, from a screenshot flag left in the build folder's cache
if(FACET_SHOTS AND FACET_VERSION MATCHES "[-+]")
    message(FATAL_ERROR "FACET_SHOTS and the test version ${FACET_VERSION} in one build: a build a player gets never has FACET_SHOTS")
endif()
if(NOT DEFINED FACET_REPO_OWNER)
    set(FACET_REPO_OWNER "Lizziies")
endif()
if(NOT DEFINED FACET_REPO_NAME)
    set(FACET_REPO_NAME "Facet")
endif()
string(REGEX REPLACE "[-+].*$" "" FACET_VERSION_CORE "${FACET_VERSION}")
string(REPLACE "." "," FACET_VERSION_RC "${FACET_VERSION_CORE},0")
set(FACET_VERSION_H ${CMAKE_CURRENT_BINARY_DIR}/FacetVersion.h)
file(CONFIGURE OUTPUT ${FACET_VERSION_H} CONTENT
    "#pragma once\n#define FACET_VERSION_STR \"${FACET_VERSION}\"\n#define FACET_VERSION_RC ${FACET_VERSION_RC}\n")

function(embed_json json cpp symbol)
    file(READ ${json} hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
    file(CONFIGURE OUTPUT ${cpp} CONTENT "static const unsigned char bytes[] = {${bytes}0x00};\nextern const char* ${symbol};\nconst char* ${symbol} = reinterpret_cast<const char*>(bytes);\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${json})
endfunction()

# sigs.json goes into the dll as bytes, so a missing or broken override file never leaves Facet without signatures;
# the loader takes it too, to offer only the Minecraft versions Facet has signatures for
set(SIGS_CPP ${CMAKE_CURRENT_BINARY_DIR}/BundledSigs.cpp)
embed_json(${CMAKE_CURRENT_SOURCE_DIR}/sigs/sigs.json ${SIGS_CPP} facetBundledSigs)
# Microsoft's download links of those versions, for the loader's version switch
set(PACKAGES_CPP ${CMAKE_CURRENT_BINARY_DIR}/BundledPackages.cpp)
embed_json(${CMAKE_CURRENT_SOURCE_DIR}/sigs/packages.json ${PACKAGES_CPP} facetBundledPackages)
# lang/translations.json goes into the dll and the loader as bytes: the language picker works offline and a
# broken or missing file can never leave Facet without its English texts
set(LANGS_CPP ${CMAKE_CURRENT_BINARY_DIR}/BundledLangs.cpp)
embed_json(${CMAKE_CURRENT_SOURCE_DIR}/lang/translations.json ${LANGS_CPP} facetBundledLangs)

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS src/*.cpp)
# Dynamic Lighting is left out until it lights the blocks around a held light source
list(FILTER SOURCES EXCLUDE REGEX "/DynamicLighting[.]cpp$")
set(MINIZ_SOURCES lib/miniz/miniz.c)
# OGG for the player's own sounds; MP3 is minimp3, header-only in core/SoundFile.cpp
set(VORBIS_SOURCES lib/stb/stb_vorbis.c)
set_source_files_properties(${VORBIS_SOURCES} PROPERTIES COMPILE_DEFINITIONS "STB_VORBIS_NO_STDIO;STB_VORBIS_NO_PUSHDATA_API")
if(MSVC)
    set_source_files_properties(${VORBIS_SOURCES} PROPERTIES COMPILE_OPTIONS "/W0")
else()
    set_source_files_properties(${VORBIS_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
endif()
file(GLOB MINHOOK_SOURCES lib/minhook/src/*.c lib/minhook/src/hde/hde64.c)
set(IMGUI_SOURCES
    lib/imgui/imgui.cpp
    lib/imgui/imgui_draw.cpp
    lib/imgui/imgui_tables.cpp
    lib/imgui/imgui_widgets.cpp
    lib/imgui/backends/imgui_impl_dx11.cpp
    lib/imgui/backends/imgui_impl_win32.cpp
)

add_library(Facet SHARED ${SOURCES} src/Facet.rc ${SIGS_CPP} ${LANGS_CPP} ${MINHOOK_SOURCES} ${MINIZ_SOURCES} ${VORBIS_SOURCES} ${IMGUI_SOURCES})
set_source_files_properties(src/Facet.rc PROPERTIES OBJECT_DEPENDS
    "${FACET_VERSION_H};${CMAKE_CURRENT_SOURCE_DIR}/loader/fonts/InstrumentSerif-Italic.ttf;${CMAKE_CURRENT_SOURCE_DIR}/loader/fonts/BricolageGrotesque-Regular.ttf;${CMAKE_CURRENT_SOURCE_DIR}/loader/fonts/BricolageGrotesque-SemiBold.ttf;${CMAKE_CURRENT_SOURCE_DIR}/loader/fonts/JetBrainsMono-Regular.ttf;${CMAKE_CURRENT_SOURCE_DIR}/loader/hero.png;${CMAKE_CURRENT_SOURCE_DIR}/CHANGELOG.md")
set_target_properties(Facet PROPERTIES PREFIX "")
target_include_directories(Facet PRIVATE src ${CMAKE_CURRENT_BINARY_DIR} lib/minhook/include lib/imgui lib/imgui/backends lib/json lib/miniz lib/stb lib/minimp3)
target_compile_definitions(Facet PRIVATE FACET_VERSION="${FACET_VERSION}" FACET_REPO_OWNER="${FACET_REPO_OWNER}" FACET_REPO_NAME="${FACET_REPO_NAME}" WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE IMGUI_DEFINE_MATH_OPERATORS MINIZ_NO_STDIO MINIZ_NO_TIME
    $<$<BOOL:${FACET_PLAYTEST}>:FACET_PLAYTEST> $<$<BOOL:${FACET_BASELINE}>:FACET_BASELINE> $<$<BOOL:${FACET_SHOTS}>:FACET_SHOTS>)
target_link_libraries(Facet PRIVATE d3d11 d3d12 dxgi d3dcompiler dwmapi imm32 version shell32 ole32 user32 ws2_32 winmm)
if(FACET_SELFTEST)
    target_sources(Facet PRIVATE ${FACET_SELFTEST_DIR}/SelfTest.cpp)
    target_include_directories(Facet PRIVATE ${FACET_SELFTEST_DIR})
    target_compile_definitions(Facet PRIVATE FACET_SELFTEST)
endif()

# the loader carries Facet.dll as resource 10, so the release is a single exe that runs from anywhere
set(FACET_PAYLOAD ${CMAKE_CURRENT_BINARY_DIR}/payload/Facet.dll)
set(FACET_PAYLOAD_RC ${CMAKE_CURRENT_BINARY_DIR}/payload/Payload.rc)
file(CONFIGURE OUTPUT ${FACET_PAYLOAD_RC} CONTENT "10 RCDATA \"${FACET_PAYLOAD}\"\n")
add_custom_command(TARGET Facet POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Facet> ${FACET_PAYLOAD}
    BYPRODUCTS ${FACET_PAYLOAD})

add_executable(FacetLoader WIN32
    loader/Main.cpp loader/View.cpp loader/Worker.cpp loader/Loading.cpp loader/Inject.cpp loader/Image.cpp loader/Lang.cpp loader/Log.cpp loader/Update.cpp loader/Channel.cpp loader/Payload.cpp
    loader/Versions.cpp loader/Store.cpp loader/Download.cpp
    src/core/MainClient.cpp src/core/Scheme.cpp src/core/Prefs.cpp src/core/Video.cpp src/core/Locale.cpp loader/Loader.rc
    ${SIGS_CPP} ${PACKAGES_CPP} ${LANGS_CPP} ${FACET_PAYLOAD_RC} ${IMGUI_SOURCES})
add_dependencies(FacetLoader Facet)
set_source_files_properties(${FACET_PAYLOAD_RC} PROPERTIES OBJECT_DEPENDS ${FACET_PAYLOAD})
target_include_directories(FacetLoader PRIVATE ${CMAKE_CURRENT_BINARY_DIR} src lib/imgui lib/imgui/backends lib/json)
target_compile_definitions(FacetLoader PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 IMGUI_DEFINE_MATH_OPERATORS
    FACET_VERSION="${FACET_VERSION}"
    FACET_REPO_OWNER="${FACET_REPO_OWNER}" FACET_REPO_NAME="${FACET_REPO_NAME}"
    $<$<BOOL:${FACET_PLAYTEST}>:FACET_PLAYTEST>)
set_source_files_properties(loader/Loader.rc PROPERTIES OBJECT_DEPENDS
    "${FACET_VERSION_H};${CMAKE_CURRENT_SOURCE_DIR}/loader/facet.ico;${CMAKE_CURRENT_SOURCE_DIR}/loader/Loader.manifest;${CMAKE_CURRENT_SOURCE_DIR}/loader/hero.png;${CMAKE_CURRENT_SOURCE_DIR}/loader/fonts/BricolageGrotesque-Regular.ttf;${CMAKE_CURRENT_SOURCE_DIR}/loader/fonts/BricolageGrotesque-SemiBold.ttf;${CMAKE_CURRENT_SOURCE_DIR}/loader/fonts/InstrumentSerif-Italic.ttf;${CMAKE_CURRENT_SOURCE_DIR}/loader/fonts/JetBrainsMono-Regular.ttf")
target_link_libraries(FacetLoader PRIVATE advapi32 bcrypt user32 windowscodecs d3d11 dxgi d3dcompiler dwmapi imm32 version shell32 ole32 winhttp)

if(MSVC)
    # /EHa: guard::call catches access violations with __try, and only with /EHa does the unwind run destructors, so
    # a fault inside a hook body cannot leave a std::mutex locked and hang the next caller
    target_compile_options(Facet PRIVATE /utf-8 /W3 /permissive- /EHa /bigobj)
    # only the pdb's file name goes into the dll, not the folder it was built in
    target_link_options(Facet PRIVATE /PDBALTPATH:%_PDB%)
    target_link_options(FacetLoader PRIVATE /PDBALTPATH:%_PDB% /MANIFEST:NO)
    target_compile_options(FacetLoader PRIVATE /utf-8 /W3 /permissive- /EHsc)
else()
    target_compile_options(Facet PRIVATE -Wall -Wno-unknown-pragmas -Wno-missing-field-initializers)
    # COM methods that return structs (ID3D12CommandQueue::GetDesc) need the MSVC calling convention
    target_compile_definitions(Facet PRIVATE WIDL_EXPLICIT_AGGREGATE_RETURNS)
    target_link_options(Facet PRIVATE -static -static-libgcc -static-libstdc++ -s)
    target_compile_options(FacetLoader PRIVATE -Wall -municode -Wno-missing-field-initializers)
    target_link_options(FacetLoader PRIVATE -municode -mwindows -static -static-libgcc -static-libstdc++ -s)
endif()
