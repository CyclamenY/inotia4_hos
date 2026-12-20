cmake_minimum_required(VERSION 3.16)
project(inotia4_shell LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Pure C++ core library with zero HarmonyOS NDK dependencies.
# Also built directly by app/tests/cpp/CMakeLists.txt for host gtest runs.
add_library(inotia4_core STATIC
    core/dat_header.cpp
    bridge/loader/elf64_image.cpp
    bridge/loader/symbol_router.cpp
    bridge/bionic_compat/bionic_compat_core.cpp
    bridge/gles_shim/gles_state_machine.cpp
    bridge/gles_shim/gles_texture_preprocess.cpp
    bridge/jni_bridge/jni_inventory.cpp
    bridge/jni_bridge/jni_runtime.cpp
    bridge/jni_bridge/jni_entry_wrappers.cpp
    bridge/jni_bridge/cresource_hooks.cpp
    bridge/jni_bridge/crypto_hash.cpp
    bridge/jni_bridge/cfont_hooks.cpp
    bridge/jni_bridge/platform_hooks.cpp
    bridge/jni_bridge/text_input_hooks.cpp
    bridge/jni_bridge/xml_string_store.cpp
    third_party/stb_vorbis.c
    bridge/audio/audio_stub.cpp
    bridge/audio/ogg_audio_backend.cpp
    bridge/audio/sound_router.cpp
    runtime/event_ring_buffer.cpp
    runtime/frame_pacing.cpp
    runtime/play_control_layout.cpp
    runtime/game_controller.cpp
)
target_include_directories(inotia4_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_source_files_properties(third_party/stb_vorbis.c
    PROPERTIES COMPILE_OPTIONS "-w")

add_library(inotia4_shell SHARED
    napi_init.cpp
    render/egl_renderer.cpp
    runtime/game_runtime_host.cpp
    bridge/loader/elf_loader.cpp
    bridge/bionic_compat/bionic_compat.cpp
    bridge/gles_shim/gles_post_process.cpp
    bridge/gles_shim/gles_shim.cpp
    bridge/jni_bridge/jni_bridge.cpp
    bridge/jni_bridge/ohos_font_rasterizer.cpp
    bridge/audio/audio_bridge.cpp
    bridge/audio/ohos_audio_backend.cpp
)
target_include_directories(inotia4_shell PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(inotia4_shell PUBLIC
    inotia4_core
    libace_napi.z.so
    libace_ndk.z.so
    libEGL.so
    libGLESv3.so
    libhilog_ndk.z.so
    libnative_drawing.so
    libohaudio.so
)
