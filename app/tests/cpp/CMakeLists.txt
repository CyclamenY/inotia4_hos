cmake_minimum_required(VERSION 3.16)
project(inotia4_cpp_tests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_testing()

# Pure C++ sources shared with the HarmonyOS NDK module (no NDK headers required).
set(INOTIA4_CPP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../entry/src/main/cpp")
add_library(inotia4_core STATIC
    "${INOTIA4_CPP_ROOT}/core/dat_header.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/loader/elf64_image.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/loader/symbol_router.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/bionic_compat/bionic_compat_core.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/gles_shim/gles_state_machine.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/gles_shim/gles_texture_preprocess.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/jni_bridge/jni_inventory.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/jni_bridge/jni_runtime.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/jni_bridge/jni_entry_wrappers.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/jni_bridge/cresource_hooks.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/jni_bridge/crypto_hash.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/jni_bridge/cfont_hooks.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/jni_bridge/platform_hooks.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/jni_bridge/text_input_hooks.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/jni_bridge/xml_string_store.cpp"
    "${INOTIA4_CPP_ROOT}/third_party/stb_vorbis.c"
    "${INOTIA4_CPP_ROOT}/bridge/audio/audio_stub.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/audio/ogg_audio_backend.cpp"
    "${INOTIA4_CPP_ROOT}/bridge/audio/sound_router.cpp"
    "${INOTIA4_CPP_ROOT}/runtime/event_ring_buffer.cpp"
    "${INOTIA4_CPP_ROOT}/runtime/frame_pacing.cpp"
    "${INOTIA4_CPP_ROOT}/runtime/play_control_layout.cpp"
    "${INOTIA4_CPP_ROOT}/runtime/game_controller.cpp"
)
target_include_directories(inotia4_core PUBLIC "${INOTIA4_CPP_ROOT}")

if(MSVC)
    set_source_files_properties("${INOTIA4_CPP_ROOT}/third_party/stb_vorbis.c"
        PROPERTIES COMPILE_OPTIONS "/W0")
else()
    set_source_files_properties("${INOTIA4_CPP_ROOT}/third_party/stb_vorbis.c"
        PROPERTIES COMPILE_OPTIONS "-w")
endif()

# Prefer a pre-installed GTest; otherwise fetch from GitHub (or use INOTIA4_GTEST_SOURCE_DIR).
find_package(GTest QUIET)
if(NOT GTest_FOUND)
    include(FetchContent)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    if(DEFINED INOTIA4_GTEST_SOURCE_DIR)
        FetchContent_Declare(googletest SOURCE_DIR "${INOTIA4_GTEST_SOURCE_DIR}")
    else()
        FetchContent_Declare(
            googletest
            URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
    endif()
    FetchContent_MakeAvailable(googletest)
endif()

add_executable(inotia4_core_tests
    core_test.cpp
    loader_test.cpp
    bionic_compat_test.cpp
    gles_shim_test.cpp
    jni_bridge_test.cpp
    text_input_bridge_test.cpp
    audio_stub_test.cpp
    audio_mixer_test.cpp
    frame_pacing_test.cpp
    play_control_layout_test.cpp
    runtime_test.cpp
)
target_link_libraries(inotia4_core_tests PRIVATE
    inotia4_core
    GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(inotia4_core_tests)
