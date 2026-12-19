#include "render/egl_renderer.h"

#include <GLES3/gl3.h>
#include <hilog/log.h>

#include <algorithm>
#include <chrono>

#include "bridge/gles_shim/gles_shim.h"
#include "runtime/frame_pacing.h"
#include "runtime/game_runtime_host.h"

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4EGL"

namespace inotia4::render {

EglRenderer::~EglRenderer() {
    Shutdown();
}

void EglRenderer::SetRuntimeHost(runtime::GameRuntimeHost* host) {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    host_ = host;
}

bool EglRenderer::Initialize(void* nativeWindow, int32_t width, int32_t height) {
    if (nativeWindow == nullptr) {
        OH_LOG_ERROR(LOG_APP, "EglRenderer::Initialize called with null nativeWindow");
        return false;
    }

    DestroySurface();

    {
        std::lock_guard<std::mutex> lock(cmdMutex_);
        nativeWindow_ = nativeWindow;
        width_ = std::max(width, 1);
        height_ = std::max(height, 1);
        pendingWidth_ = width_;
        pendingHeight_ = height_;
        stopRequested_ = false;
        paused_ = false;
        destroyGameOnExit_ = false;
        pendingResize_ = false;
        pendingPause_ = false;
        pendingResume_ = false;
        pendingGameStart_ = false;
    }

    renderThread_ = std::thread(&EglRenderer::RenderLoop, this);
    return true;
}

void EglRenderer::Resize(int32_t width, int32_t height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingWidth_ = width;
    pendingHeight_ = height;
    pendingResize_ = true;
    cmdCv_.notify_all();
}

void EglRenderer::Pause() {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingPause_ = true;
    pendingResume_ = false;
    cmdCv_.notify_all();
}

void EglRenderer::Resume() {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingResume_ = true;
    pendingPause_ = false;
    cmdCv_.notify_all();
}

void EglRenderer::RequestGameStart() {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingGameStart_ = true;
    cmdCv_.notify_all();
}

void EglRenderer::SetClearColor(float r, float g, float b, float a) {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    clearR_ = std::clamp(r, 0.0f, 1.0f);
    clearG_ = std::clamp(g, 0.0f, 1.0f);
    clearB_ = std::clamp(b, 0.0f, 1.0f);
    clearA_ = std::clamp(a, 0.0f, 1.0f);
}

void EglRenderer::UpdateTouchColor(float x, float y) {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    if (width_ <= 0 || height_ <= 0) {
        return;
    }
    const float nx = std::clamp(x / static_cast<float>(width_), 0.0f, 1.0f);
    const float ny = std::clamp(y / static_cast<float>(height_), 0.0f, 1.0f);
    clearR_ = std::clamp(0.08f + 0.35f * nx, 0.0f, 1.0f);
    clearG_ = std::clamp(0.14f + 0.25f * ny, 0.0f, 1.0f);
    clearB_ = std::clamp(0.28f + 0.25f * (1.0f - nx), 0.0f, 1.0f);
    clearA_ = 1.0f;
}

int32_t EglRenderer::Width() const {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    return width_;
}

int32_t EglRenderer::Height() const {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    return height_;
}

void EglRenderer::DestroySurface() {
    StopRenderThread(false);
}

void EglRenderer::Shutdown() {
    StopRenderThread(true);
}

void EglRenderer::StopRenderThread(bool shutdownGame) {
    std::thread threadToJoin;
    runtime::GameRuntimeHost* host = nullptr;
    {
        std::lock_guard<std::mutex> lock(cmdMutex_);
        stopRequested_ = true;
        destroyGameOnExit_ = destroyGameOnExit_ || shutdownGame;
        host = host_;
        cmdCv_.notify_all();
        if (renderThread_.joinable()) {
            threadToJoin = std::move(renderThread_);
        }
    }

    if (threadToJoin.joinable()) {
        threadToJoin.join();
    } else if (shutdownGame) {
        if (host != nullptr) {
            host->ShutdownOnRenderThread();
        }
        DestroyEglResources();
    }
}

bool EglRenderer::InitEglResources(
    void* nativeWindow,
    int32_t width,
    int32_t height,
    bool* outCreatedNewContext) {
    if (outCreatedNewContext != nullptr) {
        *outCreatedNewContext = false;
    }

    auto eglWindow = reinterpret_cast<EGLNativeWindowType>(nativeWindow);
    const EGLint surfaceAttribs[] = {
        EGL_RENDER_BUFFER, EGL_BACK_BUFFER,
        EGL_NONE
    };

    // Fast path for background -> foreground recovery: reuse the existing EGLContext so
    // libgame.so's SGL_Texture GLuints, gles_shim shaders, and GL_ALPHA format metadata survive.
    if (display_ != EGL_NO_DISPLAY && config_ != nullptr && context_ != EGL_NO_CONTEXT) {
        if (surface_ != EGL_NO_SURFACE) {
            eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroySurface(display_, surface_);
            surface_ = EGL_NO_SURFACE;
        }
        surface_ = eglCreateWindowSurface(display_, config_, eglWindow, surfaceAttribs);
        if (surface_ != EGL_NO_SURFACE &&
            eglMakeCurrent(display_, surface_, surface_, context_)) {
            eglSwapInterval(display_, 1);
            initialized_.store(true, std::memory_order_release);
            OH_LOG_INFO(LOG_APP,
                        "Reattached window surface to preserved EGLContext (%{public}dx%{public}d)",
                        width, height);
            return true;
        }
        OH_LOG_WARN(LOG_APP,
                    "Preserved EGLContext surface reattach failed (0x%{public}x), rebuilding context",
                    eglGetError());
        DestroyEglResources();
    }

    display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display_ == EGL_NO_DISPLAY) {
        OH_LOG_ERROR(LOG_APP, "eglGetDisplay failed: 0x%{public}x", eglGetError());
        return false;
    }

    EGLint majorVersion = 0;
    EGLint minorVersion = 0;
    if (!eglInitialize(display_, &majorVersion, &minorVersion)) {
        OH_LOG_ERROR(LOG_APP, "eglInitialize failed: 0x%{public}x", eglGetError());
        DestroyEglResources();
        return false;
    }

    const EGLint configAttribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16,
        EGL_NONE
    };

    EGLint numConfigs = 0;
    if (!eglChooseConfig(display_, configAttribs, &config_, 1, &numConfigs) || numConfigs <= 0) {
        OH_LOG_ERROR(LOG_APP, "eglChooseConfig failed: 0x%{public}x", eglGetError());
        DestroyEglResources();
        return false;
    }

    surface_ = eglCreateWindowSurface(display_, config_, eglWindow, surfaceAttribs);
    if (surface_ == EGL_NO_SURFACE) {
        OH_LOG_ERROR(LOG_APP, "eglCreateWindowSurface failed: 0x%{public}x", eglGetError());
        DestroyEglResources();
        return false;
    }

    // Request ES 2.0 context (fully supported on GLES 2.0/3.0+ drivers and ideal for GLES 1.1 shim).
    const EGLint contextAttribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE
    };
    context_ = eglCreateContext(display_, config_, EGL_NO_CONTEXT, contextAttribs);
    if (context_ == EGL_NO_CONTEXT) {
        OH_LOG_ERROR(LOG_APP, "eglCreateContext failed: 0x%{public}x", eglGetError());
        DestroyEglResources();
        return false;
    }

    if (!eglMakeCurrent(display_, surface_, surface_, context_)) {
        OH_LOG_ERROR(LOG_APP, "eglMakeCurrent failed: 0x%{public}x", eglGetError());
        DestroyEglResources();
        return false;
    }

    eglSwapInterval(display_, 1);
    initialized_.store(true, std::memory_order_release);
    if (outCreatedNewContext != nullptr) {
        *outCreatedNewContext = true;
    }

    OH_LOG_INFO(LOG_APP,
                "EGL render thread initialized %{public}d.%{public}d (surface %{public}dx%{public}d)",
                majorVersion, minorVersion, width, height);
    return true;
}

void EglRenderer::DestroyEglSurface() {
    initialized_.store(false, std::memory_order_release);
    if (display_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (surface_ != EGL_NO_SURFACE) {
            eglDestroySurface(display_, surface_);
            surface_ = EGL_NO_SURFACE;
        }
    }
}

void EglRenderer::DestroyEglResources() {
    initialized_.store(false, std::memory_order_release);
    bridge::gles_shim::ResetGlesShimContext();
    if (display_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context_ != EGL_NO_CONTEXT) {
            eglDestroyContext(display_, context_);
            context_ = EGL_NO_CONTEXT;
        }
        if (surface_ != EGL_NO_SURFACE) {
            eglDestroySurface(display_, surface_);
            surface_ = EGL_NO_SURFACE;
        }
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
    }
    config_ = nullptr;
}

void EglRenderer::RenderLoop() {
    void* window = nullptr;
    int32_t initW = 0;
    int32_t initH = 0;
    runtime::GameRuntimeHost* host = nullptr;
    {
        std::lock_guard<std::mutex> lock(cmdMutex_);
        window = nativeWindow_;
        initW = width_;
        initH = height_;
        host = host_;
    }

    bool createdNewContext = false;
    if (!InitEglResources(window, initW, initH, &createdNewContext)) {
        return;
    }

    if (createdNewContext) {
        bridge::gles_shim::InitializeGlesShim();
    }
    if (host != nullptr) {
        host->EnsureStartedOnRenderThread(initW, initH);
    }

    runtime::SteadyClock::time_point wakeTarget{};

    while (true) {
        bool shouldStop = false;
        bool isPaused = false;
        bool doResize = false;
        bool doPause = false;
        bool doResume = false;
        bool doGameStart = false;
        int32_t curW = 0;
        int32_t curH = 0;
        float clearR = 0.0f;
        float clearG = 0.0f;
        float clearB = 0.0f;
        float clearA = 1.0f;

        {
            std::unique_lock<std::mutex> lock(cmdMutex_);
            if (stopRequested_) {
                shouldStop = true;
            } else {
                if (pendingResize_) {
                    width_ = pendingWidth_;
                    height_ = pendingHeight_;
                    pendingResize_ = false;
                    doResize = true;
                }
                if (pendingPause_) {
                    pendingPause_ = false;
                    paused_ = true;
                    doPause = true;
                }
                if (pendingResume_) {
                    pendingResume_ = false;
                    paused_ = false;
                    doResume = true;
                }
                if (pendingGameStart_) {
                    pendingGameStart_ = false;
                    doGameStart = true;
                }
                curW = width_;
                curH = height_;
                isPaused = paused_;
                clearR = clearR_;
                clearG = clearG_;
                clearB = clearB_;
                clearA = clearA_;
                host = host_;
            }
        }

        if (shouldStop) {
            break;
        }

        if (doPause && host != nullptr) {
            host->OnPauseOnRenderThread();
        }
        if (doResume && host != nullptr) {
            host->OnResumeOnRenderThread();
            wakeTarget = {};
        }
        if (doGameStart && host != nullptr) {
            host->EnsureStartedOnRenderThread(curW, curH);
            wakeTarget = {};
        }
        if (doResize) {
            glViewport(0, 0, curW, curH);
            if (host != nullptr) {
                host->OnSurfaceChangedOnRenderThread(curW, curH);
            }
        }

        if (isPaused) {
            wakeTarget = {};
            std::unique_lock<std::mutex> lock(cmdMutex_);
            cmdCv_.wait_for(lock, std::chrono::milliseconds(100), [this]() {
                return stopRequested_ || pendingResume_ || pendingResize_ || pendingGameStart_;
            });
            continue;
        }

        if (!eglMakeCurrent(display_, surface_, surface_, context_)) {
            OH_LOG_ERROR(LOG_APP, "eglMakeCurrent failed in RenderLoop: 0x%{public}x", eglGetError());
            break;
        }

        const bool gameRunning = (host != nullptr && host->IsRunning());
        bool shouldSwap = false;
        if (gameRunning) {
            host->TickFrameOnRenderThread();
            const bool renderRequested = host->ConsumeRenderRequested();
            const bool glDirty = bridge::gles_shim::ConsumeFrameDirty();
            shouldSwap = renderRequested || glDirty;
        } else {
            glViewport(0, 0, curW, curH);
            glClearColor(clearR, clearG, clearB, clearA);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            bridge::gles_shim::DrawShimTestPrimitive(curW, curH);
            bridge::gles_shim::ConsumeFrameDirty();
            shouldSwap = true;
        }

        if (shouldSwap) {
            if (!eglSwapBuffers(display_, surface_)) {
                OH_LOG_ERROR(LOG_APP, "eglSwapBuffers failed in RenderLoop: 0x%{public}x", eglGetError());
                break;
            }
            if (gameRunning) {
                host->RecordSwapPresentedOnRenderThread();
            }
        }

        const auto now = runtime::SteadyClock::now();
        wakeTarget = runtime::ComputeNextWakeDeadline(wakeTarget, now, gameRunning);
        if (wakeTarget > now) {
            std::unique_lock<std::mutex> lock(cmdMutex_);
            cmdCv_.wait_until(lock, wakeTarget, [this]() {
                return stopRequested_ || pendingPause_ || pendingResume_ ||
                       pendingResize_ || pendingGameStart_;
            });
        }
    }

    bool destroyGame = false;
    {
        std::lock_guard<std::mutex> lock(cmdMutex_);
        destroyGame = destroyGameOnExit_;
        host = host_;
    }
    if (host != nullptr) {
        if (destroyGame) {
            host->ShutdownOnRenderThread();
        } else {
            host->OnSurfaceDestroyedOnRenderThread();
        }
    }
    if (destroyGame) {
        DestroyEglResources();
    } else {
        DestroyEglSurface();
    }
}

} // namespace inotia4::render
