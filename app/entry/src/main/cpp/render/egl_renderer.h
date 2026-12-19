#ifndef INOTIA4_RENDER_EGL_RENDERER_H
#define INOTIA4_RENDER_EGL_RENDERER_H

#include <EGL/egl.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace inotia4::runtime {
class GameRuntimeHost;
} // namespace inotia4::runtime

namespace inotia4::render {

// Manages the EGL rendering context and dedicated render thread attached to
// a HarmonyOS XComponent NativeWindow.
//
// Quick mental model for C++ devs new to OpenGL ES / EGL:
//   - EGLDisplay: connection to the platform display system.
//   - EGLConfig:  framebuffer pixel format (RGBA8888, depth, etc.).
//   - EGLSurface: drawable buffer backed by XComponent's OHNativeWindow.
//   - EGLContext: OpenGL ES state machine bound to a thread via eglMakeCurrent.
class EglRenderer {
public:
    EglRenderer() = default;
    ~EglRenderer();

    EglRenderer(const EglRenderer&) = delete;
    EglRenderer& operator=(const EglRenderer&) = delete;

    void SetRuntimeHost(runtime::GameRuntimeHost* host);

    bool Initialize(void* nativeWindow, int32_t width, int32_t height);
    void Resize(int32_t width, int32_t height);
    void Pause();
    void Resume();
    void RequestGameStart();
    void SetClearColor(float r, float g, float b, float a);
    void UpdateTouchColor(float x, float y);
    void DestroySurface();
    void Shutdown();

    bool IsInitialized() const { return initialized_.load(std::memory_order_acquire); }
    int32_t GlesMajorVersion() const { return glesMajorVersion_.load(std::memory_order_acquire); }
    int32_t Width() const;
    int32_t Height() const;

private:
    bool TryCreateEglContext(
        EGLNativeWindowType eglWindow,
        const EGLint* surfaceAttribs,
        int32_t requestedMajorVersion);
    bool InitEglResources(
        void* nativeWindow,
        int32_t width,
        int32_t height,
        bool* outCreatedNewContext);
    void DestroyEglSurface();
    void DestroyEglResources();
    void StopRenderThread(bool shutdownGame);
    void RenderLoop();

    runtime::GameRuntimeHost* host_ = nullptr;

    mutable std::mutex cmdMutex_;
    std::condition_variable cmdCv_;
    std::thread renderThread_;

    void* nativeWindow_ = nullptr;
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLConfig config_ = nullptr;
    EGLSurface surface_ = EGL_NO_SURFACE;
    EGLContext context_ = EGL_NO_CONTEXT;

    int32_t width_ = 0;
    int32_t height_ = 0;
    int32_t pendingWidth_ = 0;
    int32_t pendingHeight_ = 0;
    float clearR_ = 0.08f;
    float clearG_ = 0.16f;
    float clearB_ = 0.28f;
    float clearA_ = 1.0f;

    bool stopRequested_ = false;
    bool paused_ = false;
    bool destroyGameOnExit_ = false;
    bool pendingResize_ = false;
    bool pendingPause_ = false;
    bool pendingResume_ = false;
    bool pendingGameStart_ = false;
    std::atomic<bool> initialized_{false};
    std::atomic<int32_t> glesMajorVersion_{0};
};

} // namespace inotia4::render

#endif // INOTIA4_RENDER_EGL_RENDERER_H
