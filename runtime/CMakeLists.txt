# ---------------------------------------------------------------------------
# ShPPC: the recompiled game code (generated/ppc), compiled as one static lib.
# ---------------------------------------------------------------------------
file(GLOB SH_PPC_SOURCES CONFIGURE_DEPENDS ${SH_GENERATED_DIR}/ppc_recomp.*.cpp)
add_library(ShPPC STATIC ${SH_PPC_SOURCES} ${SH_GENERATED_DIR}/ppc_func_mapping.cpp)

target_include_directories(ShPPC PUBLIC
    ${SH_GENERATED_DIR}
    ${XR_DIR}/thirdparty/simde
    ${CMAKE_CURRENT_SOURCE_DIR}/include)

# Every generated file sees our hooks first (timebase, checked indirect calls).
set(SH_HOOKS_HEADER ${CMAKE_CURRENT_SOURCE_DIR}/include/sh_ppc_hooks.h)

if(MSVC) # clang-cl
    target_compile_options(ShPPC PUBLIC /FI${SH_HOOKS_HEADER} -msse4.1)
    # Always optimise the generated code: unoptimised it uses enormous stack frames.
    target_compile_options(ShPPC PRIVATE /W0 /O2 /clang:-fno-strict-aliasing)
else()
    target_compile_options(ShPPC PUBLIC "SHELL:-include \"${SH_HOOKS_HEADER}\"" -msse4.1)
    target_compile_options(ShPPC PRIVATE -w -O2 -fno-strict-aliasing)
endif()

# The 113k-line declarations header is included by all ~440 files.
target_precompile_headers(ShPPC PRIVATE ${SH_GENERATED_DIR}/ppc_recomp_shared.h)

# ---------------------------------------------------------------------------
# SplatterhouseRecomp: the host program
# ---------------------------------------------------------------------------
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)

file(GLOB_RECURSE SH_RUNTIME_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h)
file(GLOB_RECURSE SH_KERNEL_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/*.cpp)

# Logging stubs for every import not implemented under src/kernel.
set(SH_STUBS_CPP ${CMAKE_CURRENT_BINARY_DIR}/import_stubs.cpp)
add_custom_command(
    OUTPUT ${SH_STUBS_CPP}
    COMMAND Python3::Interpreter ${SH_ROOT}/tools/gen_import_stubs.py
            ${SH_GENERATED_DIR}/ppc_recomp_shared.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel
            ${SH_STUBS_CPP}
    DEPENDS ${SH_ROOT}/tools/gen_import_stubs.py ${SH_GENERATED_DIR}/ppc_recomp_shared.h ${SH_KERNEL_SOURCES}
    COMMENT "Generating import stubs")

# The renderer bridge is compiled with Xenia's settings (C++17, its include paths).
list(FILTER SH_RUNTIME_SOURCES EXCLUDE REGEX "/src/(gpu/xenia_bridge|apu/xenia_apu_bridge)\\.cpp$")
if(SH_RENDERER)
    add_library(ShRenderer STATIC ${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/xenia_bridge.cpp
                            ${CMAKE_CURRENT_SOURCE_DIR}/src/apu/xenia_apu_bridge.cpp)
    xe_target(ShRenderer)
    target_include_directories(ShRenderer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${XE_TP}/stb ${SH_VERSION_INCLUDE})
    target_link_libraries(ShRenderer PUBLIC xe_gpu xe_apu)
    if(WIN32)
        target_link_libraries(ShRenderer PUBLIC xe_gpu_d3d12 dxguid)
        target_compile_definitions(ShRenderer PRIVATE SH_HAVE_D3D12=1)
    endif()
else()
    add_library(ShRenderer STATIC ${CMAKE_CURRENT_SOURCE_DIR}/renderer_stub/renderer_stub.cpp
                            ${CMAKE_CURRENT_SOURCE_DIR}/renderer_stub/apu_stub.cpp)
    target_include_directories(ShRenderer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()

add_executable(SplatterhouseRecomp ${SH_RUNTIME_SOURCES} ${SH_STUBS_CPP})
if(WIN32)
    # The game's icon (launcher/game.ico): the exe and its window (Xenia loads MAINICON).
    target_sources(SplatterhouseRecomp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/splatterhouserecomp.rc)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/splatterhouserecomp.rc PROPERTIES
                                OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/launcher/game.ico;${CMAKE_SOURCE_DIR}/launcher/splash.jpg;${CMAKE_SOURCE_DIR}/launcher/versioninfo.rc")
endif()
# XenonUtils headers come via the XenonUtils link (after ShPPC, so the generated
# ppc_context.h wins over the template of the same name).
target_include_directories(SplatterhouseRecomp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${XR_DIR}/thirdparty/TinySHA1 ${SH_VERSION_INCLUDE})
# The mask screen's movie and Rick's models are packed (launcher/maskfile.h): the headers of XenonUtils' LZX.
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/sh_maskmenu.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/sh_rick.cpp PROPERTIES
                            INCLUDE_DIRECTORIES ${XR_DIR}/thirdparty/libmspack/libmspack)
target_link_libraries(SplatterhouseRecomp PRIVATE ShPPC ShRenderer XenonUtils Threads::Threads)
if(SH_HAVE_SDL)
    target_link_libraries(SplatterhouseRecomp PRIVATE SDL2::SDL2-static)
    target_compile_definitions(SplatterhouseRecomp PRIVATE SH_HAVE_SDL=1)
endif()

if(WIN32)
    target_compile_definitions(SplatterhouseRecomp PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    if(MINGW)
        target_link_libraries(SplatterhouseRecomp PRIVATE xinput1_4 winmm dxgi mfplat mfreadwrite mfuuid ole32)
        # Guest code recurses deeply; give the main thread a big stack too.
        # The map file lets tools/resolve_profile.py name profiled addresses.
        target_link_options(SplatterhouseRecomp PRIVATE -Wl,--stack,16777216 -Wl,-Map=$<TARGET_FILE_DIR:SplatterhouseRecomp>/SplatterhouseRecomp.map)
        # A windowed app (no console window); main() stays the entry point.
        target_link_options(SplatterhouseRecomp PRIVATE -Wl,--subsystem,windows)
        # Release builds drop the symbol/debug sections (the .map above keeps the names for
        # tools/resolve_profile.py); smaller exe, fewer antivirus false positives.
        target_link_options(SplatterhouseRecomp PRIVATE $<$<CONFIG:Release>:-s>)
    else()
        target_link_libraries(SplatterhouseRecomp PRIVATE xinput winmm dxgi mfplat mfreadwrite mfuuid ole32)
        target_link_options(SplatterhouseRecomp PRIVATE /MAP:$<TARGET_FILE_DIR:SplatterhouseRecomp>/SplatterhouseRecomp.map /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
    endif()
endif()
if(MSVC)
    target_compile_options(SplatterhouseRecomp PRIVATE /clang:-fno-strict-aliasing -Wno-unused-parameter)
    # Guest code recurses deeply; give the main thread a big stack too.
    target_link_options(SplatterhouseRecomp PRIVATE /STACK:16777216)
else()
    target_compile_options(SplatterhouseRecomp PRIVATE -fno-strict-aliasing -Wall -Wno-unused-parameter -Wno-unused-function)
endif()
