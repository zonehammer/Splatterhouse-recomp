// Hosts Xenia's GPU emulation (Vulkan backend) inside the runtime.
//
// Xenia's command processor, shader translator, texture / render-target caches
// and presenter are used unchanged. This file provides the few emulator
// services they expect (see runtime/xenia_shim): guest memory, host threads
// that can run the title's interrupt callback, and the "processor" that runs it.
//
// The renderer reads and writes physical memory through its own mapping, which is
// never protected. Pages it caches are write-watched in the title's views: the
// first CPU write invalidates the GPU copy (Xenia's scheme, see xe::Memory).
#include "../../../launcher/gore.h"
#include "sh_version.h"
#include "gpu/renderer.h"
#include "game.h"
#include "options.h"
#if GAME_SH
namespace sh
{
    uint32_t GuestVideoWidth();                                // kernel/misc.cpp
    bool FrontBufferSize(uint32_t& width, uint32_t& height);   // kernel/gpu.cpp
}
#endif
#include "os.h"
#include "input.h"
#include "achievements.h"
#include "keybinds.h"
#include "gpu_info.h"
#include "photo.h"
#include "music.h"
#include <fstream>
#include <future>
#include <map>
#include <ctime>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG   // the splash picture
#define STBI_NO_STDIO
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "xenia/base/cvar.h"
#include "xenia/gpu/render_target_cache.h"
#include "third_party/cpptoml/include/cpptoml.h"
#include <sstream>
#include "xenia/base/logging.h"
#include "xenia/base/system.h"
#include "xenia/cpu/processor.h"
#include "xenia/gpu/command_processor.h"
#include "xenia/gpu/graphics_system.h"
#include "xenia/gpu/register_file.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/vulkan/vulkan_graphics_system.h"
#if SH_HAVE_D3D12
#include "xenia/gpu/d3d12/d3d12_graphics_system.h"
#include "xenia/gpu/d3d12/pipeline_cache.h"
#include "xenia/gpu/d3d12/sh_colour.h"
#include "xenia/gpu/d3d12/sh_readback.h"
#endif
#include "xenia/kernel/kernel_state.h"
#include "xenia/memory.h"
#include "xenia/ui/presenter.h"
#if XE_PLATFORM_WIN32
#include "xenia/base/platform_win.h"
#include "xenia/ui/window.h"
#include "xenia/ui/window_listener.h"
#include "xenia/ui/windowed_app_context_win.h"
#include "xenia/ui/window_win.h"
#include "xenia/ui/imgui_dialog.h"
#include "xenia/ui/imgui_drawer.h"
#include "xenia/ui/immediate_drawer.h"
#include "third_party/imgui/imgui.h"
#include "third_party/imgui/imgui_internal.h"
#define STB_TRUETYPE_IMPLEMENTATION   // the F1 menu's headings (PaintBlood)
#define STBTT_STATIC
#include "third_party/imgui/imstb_truetype.h"
#endif

DECLARE_bool(log_to_stdout);
DECLARE_bool(host_present_from_non_ui_thread);
DECLARE_int32(log_level);
DECLARE_bool(gpu_allow_invalid_fetch_constants);
DECLARE_int32(draw_resolution_scale_x);
DECLARE_int32(draw_resolution_scale_y);
#if SH_HAVE_D3D12
DECLARE_bool(d3d12_allow_variable_refresh_rate_and_tearing);
DECLARE_string(render_target_path_d3d12);
#endif
DECLARE_bool(vulkan_allow_present_mode_immediate);
DECLARE_uint32(texture_cache_memory_limit_soft);
DECLARE_uint32(texture_cache_memory_limit_hard);
DECLARE_uint32(texture_cache_memory_limit_render_to_texture);
DECLARE_path(dump_shaders);
DECLARE_path(log_file);

// ---------------------------------------------------------------------------
// Shim implementations
// ---------------------------------------------------------------------------
namespace
{
    struct Watch
    {
        xe::Memory::PhysicalMemoryInvalidationCallback callback;
        void* context;
    };
    std::mutex s_watchLock;
    std::vector<std::unique_ptr<Watch>> s_watches;

    thread_local xe::kernel::XThread* t_xthread = nullptr;

    void OnPhysicalWrite(uint32_t physStart, uint32_t length)
    {
        // Like Xenia's PhysicalHeap::TriggerCallbacks: the callbacks may invalidate
        // a wider range than the written page (up to 256 KB around it); unwatching
        // what all of them invalidated saves a fault per neighbouring page.
        // All under s_watchLock, which EnablePhysicalMemoryAccessCallbacks takes
        // too: otherwise the GPU thread could upload a neighbouring page again and
        // watch it between the callbacks and the unwatch below, which then removed
        // that new watch. The GPU kept that page as valid with nothing watching
        // it, so the game's later writes never reached the GPU (NeverDead: models
        // drawn from stale data after pausing until a restart, mostly on Proton).
        std::lock_guard lock(s_watchLock);
        if (s_watches.empty())
            return;
        uint64_t first = 0, last = UINT32_MAX;
        for (auto& w : s_watches)
        {
            auto r = w->callback(w->context, physStart, length, false);
            first = std::max<uint64_t>(first, r.first);
            last = std::min<uint64_t>(last, uint64_t(r.first) + std::max<uint32_t>(r.second, 1) - 1);
        }
        uint64_t reqLast = uint64_t(physStart) + length - 1;
        first = std::min<uint64_t>(first, physStart);
        last = std::max<uint64_t>(last, reqLast);
        constexpr uint64_t kMaxExcess = 4 * 1024 * 1024;
        first = std::max<uint64_t>(first, physStart & ~(kMaxExcess - 1));
        last = std::min<uint64_t>(last, reqLast | (kMaxExcess - 1));
        if (first < physStart || last > reqLast)
            sh::renderer_host::UnwatchPhysical(uint32_t(first), uint32_t(last - first + 1));
    }
}

#if GAME_DS
namespace sh::gamesettings
{
    int SwitchCount();
    const char* SwitchLabel(int i);
    const char* SwitchHelp(int i);
    bool SwitchOn(int i);
    void SetSwitch(int i, bool on);
    bool SwitchesNeedRestart();
}
#endif

namespace xe
{
    void* Memory::RegisterPhysicalMemoryInvalidationCallback(PhysicalMemoryInvalidationCallback callback,
                                                             void* callback_context)
    {
        std::lock_guard lock(s_watchLock);
        s_watches.push_back(std::make_unique<Watch>(Watch{ callback, callback_context }));
        return s_watches.back().get();
    }

    void Memory::UnregisterPhysicalMemoryInvalidationCallback(void* callback_handle)
    {
        std::lock_guard lock(s_watchLock);
        for (auto it = s_watches.begin(); it != s_watches.end(); ++it)
            if (it->get() == callback_handle)
            {
                s_watches.erase(it);
                return;
            }
    }

    void Memory::EnablePhysicalMemoryAccessCallbacks(uint32_t physical_address, uint32_t length,
                                                     bool enable_invalidation_notifications, bool)
    {
        if (enable_invalidation_notifications)
        {
            std::lock_guard lock(s_watchLock);   // see OnPhysicalWrite
            sh::renderer_host::WatchPhysical(physical_address, length);
        }
    }

    // No native message boxes: log and carry on (FatalError aborts afterwards).
    void ShowSimpleMessageBox(SimpleMessageBoxType type, std::string_view message)
    {
        std::string text = "Xenia GPU: ";
        text.append(message);
        sh::renderer_host::Log(text.c_str());
    }
    void LaunchWebBrowser(const std::string_view) {}
    void LaunchFileExplorer(const std::filesystem::path&) {}

    namespace cpu
    {
        uint64_t Processor::ExecuteInterrupt(ThreadState* thread_state, uint32_t address, uint64_t args[],
                                             size_t arg_count)
        {
            return sh::renderer_host::CallInterrupt(thread_state, address, args, arg_count);
        }
    }

    namespace kernel
    {
        XThread* XThread::GetCurrentThread() { return t_xthread; }

        void XThread::SetActiveCpu(uint32_t cpu)
        {
            if (thread_state_)
                sh::renderer_host::SetActiveCpu(thread_state_, cpu);
        }

        struct XHostThread::Impl
        {
            std::mutex lock;
            std::condition_variable cv;
            bool done = false;
        };

        XHostThread::~XHostThread() = default;

        void XHostThread::Entry(void* p)
        {
            auto* self = static_cast<XHostThread*>(p);
            auto impl = self->impl_;
            self->thread_state_ = static_cast<cpu::ThreadState*>(sh::renderer_host::AdoptThread(self->name_.c_str()));
            t_xthread = self;
            self->host_fn_();
            t_xthread = nullptr;
            std::lock_guard lock(impl->lock);
            impl->done = true;
            impl->cv.notify_all();
        }

        X_STATUS XHostThread::Create()
        {
            impl_ = std::make_shared<Impl>();
            sh::renderer_host::StartThread(&XHostThread::Entry, this, name_.c_str());
            return X_STATUS_SUCCESS;
        }

        X_STATUS XHostThread::Wait(uint32_t, uint32_t, uint32_t, uint64_t*)
        {
            if (!impl_)
                return X_STATUS_SUCCESS;
            std::unique_lock lock(impl_->lock);
            impl_->cv.wait(lock, [&] { return impl_->done; });
            return X_STATUS_SUCCESS;
        }
    }
}

// ---------------------------------------------------------------------------
// The renderer
// ---------------------------------------------------------------------------
namespace
{
    std::unique_ptr<xe::Memory> s_memory;
    std::unique_ptr<xe::cpu::Processor> s_processor;
    std::unique_ptr<xe::kernel::KernelState> s_kernel;
    std::unique_ptr<xe::gpu::GraphicsSystem> s_graphics;
    uint32_t s_resolutionScale = 1;   // rendering resolution = 1280x720 x this

    // Width / height of the main monitor (16:9 if unknown).
    float ScreenAspect()
    {
#if XE_PLATFORM_WIN32
        int x, y, w, h;
        if (!sh::os::GameDisplayRect(x, y, w, h))
            w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
        if (w > 0 && h > 0)
            return float(w) / float(h);
#endif
        return 16.0f / 9.0f;
    }
    const char* s_backend = "Vulkan";
    std::atomic<bool> s_running{ false };

#if XE_PLATFORM_WIN32
    // The game window: Xenia's Win32 window and app context, on their own UI thread.
    struct GameWindow : xe::ui::WindowListener
    {
        std::unique_ptr<xe::ui::Win32WindowedAppContext> app;
        std::unique_ptr<xe::ui::Window> window;
        std::mutex lock;
        std::condition_variable cv;
        bool ready = false, ok = false;

        void OnClosing(xe::ui::UIEvent&) override
        {
            sh::renderer_host::Log("Window closed: exiting");
            sh::renderer_host::ExitProcess();
        }

        static void Thread(void* p)
        {
            auto* self = static_cast<GameWindow*>(p);
            self->app = std::make_unique<xe::ui::Win32WindowedAppContext>(GetModuleHandleW(nullptr), SW_SHOWNORMAL);
            bool ok = self->app->Initialize();
            if (ok)
            {
                uint32_t height = s_resolutionScale >= 2 ? 1080 : 720;
                float aspect = sh::options::Widescreen() ? std::max(16.0f / 9.0f, ScreenAspect()) : 16.0f / 9.0f;
                self->window = xe::ui::Window::Create(*self->app, "Splatterhouse (recompiled)", uint32_t(height * aspect + 0.5f),
                                                      height);
                ok = self->window && (self->window->AddListener(self), self->window->Open());
                // On the chosen display (splatterhouse.ini monitor): centred there, so
                // fullscreen (which uses the window's display) goes there too.
                int mx, my, mw, mh;
                bool chosen = ok && !sh::options::Monitor().empty() && sh::os::GameDisplayRect(mx, my, mw, mh);
                int sx, sy, sw, shh;
                if (ok && sh::options::RememberWindow() && sh::options::SavedWindow(sx, sy, sw, shh))
                {
                    // The last size and position, when its centre is still on a display
                    // (and on the chosen one, if a display is chosen).
                    POINT centre{ sx + sw / 2, sy + shh / 2 };
                    HMONITOR on = MonitorFromPoint(centre, MONITOR_DEFAULTTONULL);
                    MONITORINFO mi{ sizeof(mi) };
                    bool fits = on && GetMonitorInfoW(on, &mi);
                    if (fits && chosen)
                        fits = mi.rcMonitor.left == mx && mi.rcMonitor.top == my;
                    if (fits)
                    {
                        HWND hwnd = static_cast<xe::ui::Win32Window*>(self->window.get())->hwnd();
                        SetWindowPos(hwnd, nullptr, sx, sy, sw, shh, SWP_NOZORDER | SWP_NOACTIVATE);
                        chosen = false;
                        char text[128];
                        std::snprintf(text, sizeof(text), "Window: restored %dx%d at %d,%d", sw, shh, sx, sy);
                        sh::renderer_host::Log(text);
                    }
                }
                if (chosen)
                {
                    HWND hwnd = static_cast<xe::ui::Win32Window*>(self->window.get())->hwnd();
                    RECT r;
                    GetWindowRect(hwnd, &r);
                    int ww = std::min<int>(r.right - r.left, mw), wh = std::min<int>(r.bottom - r.top, mh);
                    SetWindowPos(hwnd, nullptr, mx + (mw - ww) / 2, my + (mh - wh) / 2, ww, wh,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            {
                std::lock_guard l(self->lock);
                self->ready = true;
                self->ok = ok;
                self->cv.notify_all();
            }
            if (ok)
                self->app->RunMainMessageLoop();
            sh::renderer_host::ExitProcess();
        }

        // Repaints the window at 60 Hz from its own thread (WM_PAINT), so presentation
        // never depends on a single paint request getting through.
        static void RepaintThread(void* p)
        {
            auto* self = static_cast<GameWindow*>(p);
            // Repaint at (a little above) the guest vblank rate, so the window
            // shows every frame at 120/144 FPS too (it was a fixed 16 ms).
            auto next = std::chrono::steady_clock::now();
            for (;;)
            {
                uint32_t hz = std::max<uint32_t>(xe::gpu::sh_vsync_hz.load(), 60);
                next += std::chrono::microseconds(1000000 / (hz + hz / 8));
                auto now = std::chrono::steady_clock::now();
                if (next < now)
                    next = now;
                else
                    std::this_thread::sleep_until(next);
                if (self->window)
                    self->window->RequestPaint();
                // About once a second: remember the window's size and position once
                // it has stayed put (windowed only: not fullscreen, minimised or maximised).
                static auto lastWindowCheck = std::chrono::steady_clock::now();
                static RECT lastRect{}, savedRect{};
                if (self->window && sh::options::RememberWindow() && now - lastWindowCheck > std::chrono::seconds(1))
                {
                    lastWindowCheck = now;
                    HWND hwnd = static_cast<xe::ui::Win32Window*>(self->window.get())->hwnd();
                    RECT rc;
                    if (hwnd && !IsIconic(hwnd) && !IsZoomed(hwnd) && (GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) &&
                        GetWindowRect(hwnd, &rc))
                    {
                        if (EqualRect(&rc, &lastRect) && !EqualRect(&rc, &savedRect))
                        {
                            savedRect = rc;
                            sh::options::SetSavedWindow(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
                        }
                        lastRect = rc;
                    }
                }
#if SH_HAVE_D3D12
                // Every 10 s: draws skipped while their shader was compiling.
                static auto lastReport = std::chrono::steady_clock::now();
                static uint64_t reported = 0;
                if (now - lastReport > std::chrono::seconds(10))
                {
                    lastReport = now;
                    uint64_t skipped = xe::gpu::d3d12::sh_skipped_draws.load();
                    if (skipped != reported)
                    {
                        char text[128];
                        std::snprintf(text, sizeof(text), "Renderer: %llu draws skipped while their shaders compiled (%llu in total)",
                                      (unsigned long long)(skipped - reported), (unsigned long long)skipped);
                        sh::renderer_host::Log(text);
                        reported = skipped;
                    }
                }
#endif
            }
        }

        bool Open()
        {
            sh::renderer_host::StartThread(&GameWindow::Thread, this, "UI");
            std::unique_lock l(lock);
            cv.wait(l, [&] { return ready; });
            return ok;
        }
    };
    GameWindow* s_window = nullptr;

    // ---- Settings overlay (F1) and FPS counter, drawn with Xenia's Dear ImGui ----
    std::unique_ptr<xe::ui::ImmediateDrawer> s_immediateDrawer;
    std::unique_ptr<xe::ui::ImGuiDrawer> s_imgui;

    // The settings overlay's fonts: a real UI font rasterised large (Xenia's
    // own is a 10 px bitmap font, blurry when scaled up), regular + bold.
    constexpr float kOverlayFontPx = 32.0f;
    ImFont* s_fontRegular = nullptr;
    ImFont* s_fontBold = nullptr;
    ImFont* s_fontPlain = nullptr, *s_fontHeavy = nullptr;   // values and help; names (Impact)
    constexpr const char* kHeavyFont = "C:\\Windows\\Fonts\\impact.ttf";
    void LoadOverlayFonts(ImGuiIO& io)
    {
        static const char* kRegular[] = {
            "C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf", "C:\\Windows\\Fonts\\tahoma.ttf",
            "/usr/share/fonts/google-noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
            "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
            "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        };
        static const char* kBold[] = {
            "C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf", "C:\\Windows\\Fonts\\tahomabd.ttf",
            "/usr/share/fonts/google-noto/NotoSans-Bold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf",
            "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        };
        static const ImWchar kRanges[] = { 0x0020, 0x00FF, 0x2013, 0x2026, 0x2190, 0x2193, 0 };
        auto load = [&](const char* const* list, size_t n, int detail = 1) -> ImFont* {
            for (size_t i = 0; i < n; i++)
                if (std::filesystem::exists(list[i]))
                {
                    ImFontConfig cfg;
                    cfg.OversampleH = 2;
                    cfg.OversampleV = 1;
                    if (ImFont* f = io.Fonts->AddFontFromFileTTF(list[i], kOverlayFontPx * detail, &cfg, kRanges))
                    {
                        f->Scale = 1.0f / detail;   // the same size, sharper when drawn large
                        return f;
                    }
                }
            return nullptr;
        };
        s_fontRegular = load(kRegular, sizeof(kRegular) / sizeof(kRegular[0]));
        s_fontBold = load(kBold, sizeof(kBold) / sizeof(kBold[0]));
        if (!s_fontBold)
            s_fontBold = s_fontRegular;
        // The F1 menu: heavy lettering for names, a plain one for values and help.
        static const char* kPlain[] = { "C:\\Windows\\Fonts\\seguisb.ttf", "C:\\Windows\\Fonts\\arialbd.ttf",
                                        "/usr/share/fonts/liberation-sans/LiberationSans-Bold.ttf",
                                        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf" };
        s_fontPlain = load(kPlain, sizeof(kPlain) / sizeof(kPlain[0]), 2);
        static const char* kHeavy[] = { kHeavyFont };
        s_fontHeavy = load(kHeavy, 1, 2);
        sh::renderer_host::Log(s_fontRegular ? "Overlay: UI font loaded" : "Overlay: no UI font found - Xenia's bitmap font");
    }
    std::atomic<bool> s_overlayOpen{ false };
    std::atomic<float> s_quitHold{ -1.0f };   // pause menu quit hint (SetQuitHold)
    class OverlayDialog;
    OverlayDialog* s_overlay = nullptr;   // UI thread only
    bool s_nisUnsupported = false;        // UI thread only

    // Achievement pop-ups and icons (UI thread only).
    constexpr double kPopupSeconds = 6.0;
    bool s_popupActive = false;
    sh::achievements::Achievement s_popup;
    std::chrono::steady_clock::time_point s_popupStart;
    std::map<uint32_t, std::unique_ptr<xe::ui::ImmediateTexture>> s_icons;

    xe::ui::ImmediateTexture* AchievementIcon(uint32_t imageId)
    {
        auto it = s_icons.find(imageId);
        if (it != s_icons.end())
            return it->second.get();
        std::unique_ptr<xe::ui::ImmediateTexture> texture;
        auto png = sh::achievements::Image(imageId);
        int w = 0, h = 0, n = 0;
        if (!png.empty() && s_immediateDrawer)
            if (stbi_uc* rgba = stbi_load_from_memory(png.data(), int(png.size()), &w, &h, &n, 4))
            {
                texture = s_immediateDrawer->CreateTexture(uint32_t(w), uint32_t(h),
                                                           xe::ui::ImmediateTextureFilter::kLinear, false, rgba);
                stbi_image_free(rgba);
            }
        auto* raw = texture.get();
        s_icons[imageId] = std::move(texture);
        return raw;
    }

    // The F1 menu's pictures (launcher/gore.h, the same as the launcher's). Painted on
    // another thread as the game starts, made into textures the first time the menu
    // opens (UI thread). Sizes are for a 1080p screen.
    constexpr const char* kSectionNames[] = { "General", "Display", "Graphics",
#if GAME_FR
                                              "Character",
#endif
#if GAME_DS
                                              "Game",
#endif
                                              "Performance", "Controls",
#if GAME_SH
                                              "Cheats",
#endif
                                              "Achievements" };
    constexpr int kSectionCount = int(std::size(kSectionNames));
    constexpr int kPageW = 2000, kPageH = 1080;   // a little past the right edge, for wider screens
    constexpr int kBarPad = 10;
    template <class T>
    struct Pictures
    {
        T page, heads[kSectionCount], row, tab, tabLit, button, buttonLit, trough, energy, notch, marker, eyesOn, eyesOff;
        // Every picture of one set with the same one of another.
        template <class U, class F>
        void With(Pictures<U>& o, F&& f)
        {
            f(page, o.page), f(row, o.row), f(tab, o.tab), f(tabLit, o.tabLit), f(button, o.button), f(buttonLit, o.buttonLit);
            f(trough, o.trough), f(energy, o.energy), f(notch, o.notch), f(marker, o.marker), f(eyesOn, o.eyesOn), f(eyesOff, o.eyesOff);
            for (int i = 0; i < kSectionCount; i++)
                f(heads[i], o.heads[i]);
        }
    };
    struct HeadPlace { int left = 0, middle = 0; } s_headPlace[kSectionCount];   // where the text sits in its picture
    using BloodArt = Pictures<sh::blood::Image>;
    using BloodTextures = Pictures<std::unique_ptr<xe::ui::ImmediateTexture>>;
    std::future<BloodArt> s_bloodArt;
    std::unique_ptr<BloodTextures> s_blood;

    // A section's name in wet, dripping letters (empty without the font: plain lettering then).
    sh::blood::Image PaintHead(const std::vector<uint8_t>& font, const char* name, HeadPlace& place)
    {
        stbtt_fontinfo info;
        if (font.empty() || !stbtt_InitFont(&info, font.data(), stbtt_GetFontOffsetForIndex(font.data(), 0)))
            return {};
        int x0, y0, x1, y1;
        stbtt_GetCodepointBox(&info, 'H', &x0, &y0, &x1, &y1);
        const float tall = float(std::max(1, y1));
        std::string text(name);
        for (char& c : text)
            c = char(std::toupper(static_cast<unsigned char>(c)));
        float cap = sh::gore::kHeadSize, wide = 0;
        for (;; cap -= 4)
        {
            wide = 0;
            for (char c : text)
            {
                int advance = 0, bearing = 0;
                stbtt_GetCodepointHMetrics(&info, c, &advance, &bearing);
                wide += advance * cap / tall + cap * 0.04f;
            }
            if (wide <= 800 || cap < 60)
                break;
        }
        const int pad = int(cap / 4);
        sh::blood::Mask m(int(wide) + pad * 2, int(cap * 2.12f) + pad);
        float x = float(pad);
        for (char c : text)
        {
            int w = 0, h = 0, ox = 0, oy = 0, advance = 0, bearing = 0;
            const float scale = cap / tall;
            if (unsigned char* bits = stbtt_GetCodepointBitmapSubpixel(&info, scale, scale, x - std::floor(x), 0, c, &w, &h, &ox, &oy))
            {
                for (int j = 0; j < h; j++)
                    for (int i = 0; i < w; i++)
                    {
                        const int px = int(x) + ox + i, py = pad + int(cap) + oy + j;
                        if (px >= 0 && py >= 0 && px < m.w && py < m.h)
                            m.At(px, py) = std::max(m.At(px, py), bits[j * w + i] / 255.0f);
                    }
                stbtt_FreeBitmap(bits, nullptr);
            }
            stbtt_GetCodepointHMetrics(&info, c, &advance, &bearing);
            x += advance * scale + cap * 0.04f;
        }
        place = { pad, pad + int(cap / 2) };
        return sh::gore::Painted(std::move(m), cap, pad + int(cap), 7 + uint32_t(text.size()) * 3, 0.62f);
    }

    void PaintBlood()
    {
        s_bloodArt = std::async(std::launch::async, [] {
            namespace gore = sh::gore;
            BloodArt a;
            a.page = gore::Page(kPageW, kPageH, 1, {}, true);
            a.row = gore::Slash(int(gore::kRowW), int(gore::kRowH), 1, 18, { 200, 10, 8 }, 1.5f);
            a.tab = gore::Slash(614, 76, 1, 71, { 176, 9, 8 }, 1.5f, 6);
            a.tabLit = gore::Slash(614, 76, 1, 71, { 232, 16, 12 }, 1.5f, 6);
            a.button = gore::Slash(300, 58, 1, 200, gore::kClot, 1.9f);
            a.buttonLit = gore::Slash(300, 58, 1, 200, { 226, 14, 10 }, 1.9f);
            const int bw = int(gore::kBarW), bh = int(gore::kBarH);
            a.trough = gore::Trough(bw, bh, kBarPad);
            a.energy = gore::Energy(bw, bh);
            a.notch = gore::Wedge(6 + int(bh * gore::kBarLean), bh, 5);
            a.marker = gore::Wedge(13 + int((bh + 12) * gore::kBarLean), bh + 12, 8);
            a.eyesOn = gore::Eyes(60, true), a.eyesOff = gore::Eyes(60, false);   // drawn smaller
            std::ifstream file(kHeavyFont, std::ios::binary);
            const std::vector<uint8_t> font{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
            for (int i = 0; i < kSectionCount; i++)
                a.heads[i] = PaintHead(font, kSectionNames[i], s_headPlace[i]);
            return a;
        });
    }
    BloodTextures* Blood()
    {
        if (!s_blood && s_bloodArt.valid() && s_immediateDrawer)
        {
            BloodArt a = s_bloodArt.get();
            s_blood = std::make_unique<BloodTextures>();
            s_blood->With(a, [](std::unique_ptr<xe::ui::ImmediateTexture>& t, const sh::blood::Image& m) {
                if (m.w && m.h)
                    t = s_immediateDrawer->CreateTexture(uint32_t(m.w), uint32_t(m.h), xe::ui::ImmediateTextureFilter::kLinear, false, m.rgba.data());
            });
        }
        return s_blood.get();
    }

    bool PopupPending()
    {
        return s_popupActive || (sh::options::AchievementPopups() && sh::achievements::HasPopup());
    }

    // The splash picture as the game starts (launcher/splash.jpg, inside the exe): held,
    // then faded out over whatever the game is showing by then. Drawn over the game,
    // which loads underneath as usual, so starting takes no longer. UI thread only.
    constexpr double kSplashHold = 3.3, kSplashFade = 1.2;   // seconds
    bool s_splashDone = false;
    std::unique_ptr<xe::ui::ImmediateTexture> s_splash;
    std::chrono::steady_clock::time_point s_splashStart;

    void LoadSplash()
    {
        HRSRC found = FindResourceW(nullptr, L"SPLASH", MAKEINTRESOURCEW(10));   // RT_RCDATA
        HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
        const void* data = loaded ? LockResource(loaded) : nullptr;
        int w = 0, h = 0, n = 0;
        if (stbi_uc* rgba = data ? stbi_load_from_memory(static_cast<const stbi_uc*>(data), int(SizeofResource(nullptr, found)),
                                                         &w, &h, &n, 4)
                                 : nullptr)
        {
            s_splash = s_immediateDrawer->CreateTexture(uint32_t(w), uint32_t(h), xe::ui::ImmediateTextureFilter::kLinear,
                                                        false, rgba);
            stbi_image_free(rgba);
        }
        s_splashStart = std::chrono::steady_clock::now();
        sh::renderer_host::Log(s_splash ? "Splash: shown" : "Splash: no picture");
    }

    void DrawSplash(const ImGuiIO& io)
    {
        if (s_splashDone)
            return;
        if (!s_splash)
            LoadSplash();
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_splashStart).count();
        // Opening the F1 menu puts it away at once.
        if (!s_splash || s_overlayOpen || t >= kSplashHold + kSplashFade)
        {
            s_splashDone = true;
            s_splash.reset();
            sh::renderer_host::Log("Splash: finished");
            return;
        }
        const float alpha = float(std::clamp(1.0 - (t - kSplashHold) / kSplashFade, 0.0, 1.0));
        // The whole picture, as large as fits, with black around it on other screen shapes.
        const ImVec2 size = io.DisplaySize;
        const float fit = std::min(size.x / float(s_splash->width), size.y / float(s_splash->height));
        const float x0 = std::floor((size.x - s_splash->width * fit) / 2), y0 = std::floor((size.y - s_splash->height * fit) / 2);
        const float x1 = size.x - x0, y1 = size.y - y0;
        const ImU32 black = ImGui::GetColorU32(ImVec4(0, 0, 0, alpha));
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        if (y0 > 0)
        {
            dl->AddRectFilled(ImVec2(0, 0), ImVec2(size.x, y0), black);
            dl->AddRectFilled(ImVec2(0, y1), size, black);
        }
        if (x0 > 0)
        {
            dl->AddRectFilled(ImVec2(0, y0), ImVec2(x0, y1), black);
            dl->AddRectFilled(ImVec2(x1, y0), ImVec2(size.x, y1), black);
        }
        dl->AddImage(reinterpret_cast<ImTextureID>(s_splash.get()), ImVec2(x0, y0), ImVec2(x1, y1), ImVec2(0, 0), ImVec2(1, 1),
                     ImGui::GetColorU32(ImVec4(1, 1, 1, alpha)));
    }

    // Post-processing from the options (UI thread).
    void ApplyPostProcessing()
    {
        xe::gpu::sh_film_grain = float(sh::options::FilmGrain()) / 100.0f;
        xe::gpu::sh_force_aniso = sh::options::AnisotropicFiltering();
#if SH_HAVE_D3D12
        xe::gpu::d3d12::sh_async_pipelines = sh::options::AsyncShaders();
        xe::gpu::d3d12::sh_brightness = sh::options::Brightness();
        xe::gpu::d3d12::sh_contrast = sh::options::Contrast();
        xe::gpu::d3d12::sh_gamma = sh::options::Gamma();
        xe::gpu::d3d12::sh_saturation = sh::options::Saturation();
        xe::gpu::d3d12::sh_screen_filter = sh::options::ScreenFilter();
        xe::gpu::d3d12::sh_screen_filter_strength = sh::options::ScreenFilterStrength();
#endif
        if (!s_graphics)
            return;
        if (auto* cp = s_graphics->command_processor())
            cp->SetDesiredSwapPostEffect(xe::gpu::CommandProcessor::SwapPostEffect(sh::options::Antialiasing()));
        if (auto* presenter = s_graphics->presenter())
        {
            auto config = presenter->GetGuestOutputPaintConfigFromUIThread();
            config.SetEffect(xe::ui::Presenter::GuestOutputPaintConfig::Effect(sh::options::Filter()));
            config.SetNisSharpness(float(sh::options::Sharpness()) / 100.0f);
            presenter->SetGuestOutputPaintConfigFromUIThread(config);
            s_nisUnsupported = !presenter->IsNisSupported();
        }
    }

    class OverlayDialog final : public xe::ui::ImGuiDialog
    {
    public:
        explicit OverlayDialog(xe::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

    protected:
        void OnClose() override { s_overlay = nullptr; }

        void OnDraw(ImGuiIO& io) override
        {
            // Readable at any window size (Xenia's font is 10 px).
            float scale = std::max(1.5f, io.DisplaySize.y / 540.0f);
            // Text the size Xenia's 10 px font had at this scale (a touch larger
            // for the UI font's shorter letters).
            io.FontGlobalScale = s_fontRegular ? scale * 11.0f / kOverlayFontPx : scale;
            if (s_fontRegular)
                io.FontDefault = s_fontRegular;

            UpdateFps();
            if (sh::options::ShowFps())
            {
                ImGui::SetNextWindowPos(ImVec2(8 * scale, 8 * scale));
                ImGui::SetNextWindowBgAlpha(0.45f);
                ImGui::Begin("##fps", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                                 ImGuiWindowFlags_NoNav);
                ImGui::TextColored(ImVec4(0.92f, 0.16f, 0.13f, 1.0f), "%.0f FPS", fps_);   // blood, as the launcher
                ImGui::End();
            }

            DrawPopup(io, scale);

            if (s_overlayOpen)
            {
                FeedPad(io);
                DrawSettings(io, scale);
            }
            else
            {
                s_settingsShown = false;
                DrawQuitHint(io, scale);
                DrawPhoto(io, scale);
            }

            DrawSplash(io);

            if (s_splashDone && !s_overlayOpen && !sh::options::ShowFps() && !PopupPending() && s_quitHold < 0 &&
                !sh::photo::Active() && sh::photo::Toast().empty())
                Close();
        }

    private:
        // Controller navigation for the F1 menu: every connected controller drives it
        // (d-pad or left stick: up / down move through the sections, right or A goes into the
        // open one's options; there up / down move on to the buttons at the foot, left /
        // right change the lit option, B goes back to the sections and then closes; LB / RB
        // change section from anywhere; the right stick scrolls). Back + Start opens and closes it (input.cpp).
        static inline int s_tabCurrent = 0, s_tabRequest = -1, s_tabCount = 1;
        static inline uint16_t s_padPrev = 0;
        static inline bool s_padFocus = false, s_settingsShown = false;
        static inline int s_rowStep = 0;            // left / right on the lit option, this frame
        static inline int s_focusRow = 0, s_focusSection = 0;   // frames left to move the cursor there
        static inline int s_sectionLit = -1;        // the section under the cursor, in the row along the top
        // The stops the controller makes going down: each option (and each line of the
        // key list), then the buttons at the foot. A stop can hold several items side by side.
        static inline int s_stopNow = -1, s_stopCount = 0;      // being drawn; last frame's number of them
        static inline int s_stopOn = -1, s_colOn = 0, s_colsOn = 1;   // where the cursor is
        static inline int s_stopWant = -1, s_colWant = 0;       // where it goes this frame
        static inline int s_pendingVert = 0;
        static inline bool s_footFromList = false;   // the foot was reached from the sections, not the options
        static inline float s_padScroll = 0;
        static inline bool s_padBack = false;   // B pressed this frame with a list or pop-up open
        static inline bool s_menuClose = false;
        static inline int s_questionFrom = 0;   // the foot button whose question is open

        static void FeedPad(ImGuiIO& io)
        {
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
            io.KeyRepeatDelay = 0.45f;   // a slow tap moves one row, not two
            sh::HostPadState p;
            if (sh::OverlayPadState(p))
                io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
            else
                io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
            // Which way the d-pad or the left stick points: one axis at a time, so pushing
            // the stick down a little crooked doesn't also change an option.
            static int s_side = 0, s_vert = 0;
            static double s_sideNext = 0, s_vertNext = 0;
            const int reachX = s_side ? 11000 : 17000, reachY = s_vert ? 11000 : 17000;
            const bool mostlyX = std::abs(int(p.lx)) > std::abs(int(p.ly));
            int vert = (p.buttons & 0x0002) ? 1 : (p.buttons & 0x0001) ? -1
                       : !mostlyX && p.ly < -reachY ? 1 : !mostlyX && p.ly > reachY ? -1 : 0;
            int side = vert ? 0 : (p.buttons & 0x0004) ? -1 : (p.buttons & 0x0008) ? 1
                       : mostlyX && p.lx < -reachX ? -1 : mostlyX && p.lx > reachX ? 1 : 0;
            // One step when it is pressed, then repeats while held.
            const double time = ImGui::GetTime();
            auto step = [time](int now, int& before, double& next, double repeat) {
                bool fresh = now != before, go = now && (fresh || time >= next);
                if (go || fresh)
                    next = time + (fresh ? 0.4 : repeat);
                before = now;
                return go ? now : 0;
            };
            const bool sideFresh = side != s_side;
            const int goSide = step(side, s_side, s_sideNext, 0.09), goVert = step(vert, s_vert, s_vertNext, 0.12);

            // The menu has its own order: the sections, the options from top to bottom, the
            // buttons at the foot. ImGui picks whatever is nearest on the screen, which
            // jumped between them; it only moves inside an open list, a pop-up and a
            // slider being dragged.
            const bool free = !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
            s_rowStep = 0;
            if (free && (goSide || goVert || p.buttons))
            {
                ImGui::GetCurrentContext()->NavDisableHighlight = false;   // the controller's cursor, not the mouse's
                ImGui::GetCurrentContext()->NavDisableMouseHover = true;
            }
            if (free && s_focusRow > 0)
            {
                if (goVert)
                    s_pendingVert = goVert;   // still on its way into the options: move once there
            }
            else if (free)
            {
                const int down = goVert ? goVert : s_pendingVert, foot = s_stopCount - 1;
                s_pendingVert = 0;
                if (s_sectionLit >= 0 || s_focusSection > 0 || s_stopOn < 0)   // the sections (or nowhere: back to them)
                {
                    if (s_sectionLit < 0 && !s_focusSection)
                    {
                        if (down || goSide)
                            s_focusSection = 2;
                    }
                    else if (down > 0 && s_tabCurrent == s_tabCount - 1)   // past the last: the buttons at the foot
                    {
                        s_focusSection = 0;
                        s_stopWant = foot, s_colWant = 0, s_footFromList = true;
                    }
                    else if (down && s_tabCurrent + down >= 0)
                    {
                        s_tabRequest = s_tabCurrent + down;
                        s_focusSection = 2;
                    }
                    else if (goSide > 0 && sideFresh)
                        s_focusRow = 2, s_focusSection = 0;
                }
                else if (down)
                {
                    if (s_stopOn + down < 0 || (down < 0 && s_stopOn == foot && s_footFromList))
                        s_focusSection = 2, s_footFromList = false;
                    else if (s_stopOn + down <= foot)
                        s_stopWant = s_stopOn + down, s_colWant = s_stopOn == foot ? 0 : s_colOn, s_footFromList = false;
                }
                else if (goSide && s_rowFocusNext)
                    s_rowStep = goSide;
                else if (goSide)
                    s_stopWant = s_stopOn, s_colWant = std::clamp(s_colOn + goSide, 0, s_colsOn - 1);
            }
            const bool guided = !free;
            io.AddKeyEvent(ImGuiKey_GamepadFaceDown, (p.buttons & 0x1000) != 0);
            io.AddKeyEvent(ImGuiKey_GamepadFaceRight, (p.buttons & 0x2000) != 0);
            io.AddKeyEvent(ImGuiKey_GamepadDpadUp, guided && goVert < 0);
            io.AddKeyEvent(ImGuiKey_GamepadDpadDown, guided && goVert > 0);
            io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, guided && goSide < 0);
            io.AddKeyEvent(ImGuiKey_GamepadDpadRight, guided && goSide > 0);
            // The right stick scrolls the options (a list that is open: as the mouse wheel).
            s_padScroll = free && std::abs(int(p.ry)) > 9000 ? -p.ry / 32767.0f * ImGui::GetFontSize() * 40 * io.DeltaTime : 0.0f;
            if (!free && std::abs(int(p.ry)) > 9000)
                io.AddMouseWheelEvent(0, p.ry / 32767.0f * 0.35f);

            uint16_t pressed = p.buttons & ~s_padPrev;
            s_padPrev = p.buttons;
            if (pressed & 0x0100)   // LB
                s_tabRequest = (s_tabCurrent + s_tabCount - 1) % s_tabCount;
            if (pressed & 0x0200)   // RB
                s_tabRequest = (s_tabCurrent + 1) % s_tabCount;
            if (pressed & 0x0300)
                s_focusRow = 2, s_focusSection = 0;
            s_padBack = (pressed & 0x2000) && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
            // B with nothing open or being edited: back to the sections, or close the menu.
            if ((pressed & 0x2000) && free)
            {
                if (s_stopOn >= 0)
                    s_focusSection = 2, s_focusRow = 0;
                else
                    sh::renderer::ToggleOverlay();
            }
            if (pressed)
                s_padFocus = true;
        }

        void UpdateFps()
        {
            auto now = std::chrono::steady_clock::now();
            uint32_t frames = s_graphics && s_graphics->command_processor() ? s_graphics->command_processor()->sh_swap_count() : 0;
            double dt = std::chrono::duration<double>(now - fpsStart_).count();
            if (dt >= 0.5)
            {
                fps_ = (frames - fpsFrames_) / dt;
                fpsFrames_ = frames;
                fpsStart_ = now;
            }
        }

        void DrawPopup(ImGuiIO& io, float scale)
        {
            if (!s_popupActive)
            {
                if (!sh::options::AchievementPopups())
                {
                    sh::achievements::Achievement skip;
                    while (sh::achievements::PopPopup(skip)) {}
                    return;
                }
                if (!sh::achievements::PopPopup(s_popup))
                    return;
                s_popupActive = true;
                s_popupStart = std::chrono::steady_clock::now();
            }
            double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_popupStart).count();
            if (t >= kPopupSeconds)
            {
                s_popupActive = false;
                return;
            }
            float alpha = float(std::min({ t / 0.3, (kPopupSeconds - t) / 0.5, 1.0 }));
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8 * scale);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2 * scale);   // a blood edge (as the launcher)
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.72f, 0.06f, 0.06f, 0.9f));
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, 24 * scale), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
            ImGui::SetNextWindowBgAlpha(0.85f);
            ImGui::Begin("##achievement", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                             ImGuiWindowFlags_NoSavedSettings);
            if (auto* icon = AchievementIcon(s_popup.imageId))
            {
                float size = 40 * scale;
                ImGui::Image(reinterpret_cast<ImTextureID>(icon), ImVec2(size, size));
                ImGui::SameLine();
            }
            ImGui::BeginGroup();
            ImGui::TextColored(ImVec4(0.92f, 0.22f, 0.22f, 1.0f), "Achievement unlocked - %uG", s_popup.gamerscore);
            ImGui::TextUnformatted(s_popup.name.c_str());
            if (!s_popup.description.empty())
                ImGui::TextDisabled("%s", s_popup.description.c_str());
            ImGui::EndGroup();
            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(3);
        }

        void DrawAchievements(float scale)
        {
            auto list = sh::achievements::List();
            if (list.empty())
            {
                ImGui::TextDisabled("No achievement data found in default.xex");
                return;
            }
            uint32_t unlocked = 0, score = 0, total = 0;
            for (auto& a : list)
            {
                total += a.gamerscore;
                if (a.unlocked)
                {
                    unlocked++;
                    score += a.gamerscore;
                }
            }
            BeginRows("achievements");
            char summary[64];
            std::snprintf(summary, sizeof(summary), "%u of %zu  %u/%uG", unlocked, list.size(), score, total);
            Row("Unlocked");
            {
                // The score as a bar, the count beside it.
                const float u = Unit(), y = s_rowAt.y - sh::gore::kRowH * u * 0.5f;
                if (total)
                    Bar(ImVec2(s_valueX, y), s_valueW * 0.52f, float(score) / total);
                Words(ImGui::GetWindowDrawList(), PlainFont(), 25 * u, s_valueX + s_valueW - 16 * u, y, s_valueW * 0.44f, kAsh, summary, 1);
            }
            bool popups = sh::options::AchievementPopups();
            if (RowCheck("Pop-ups", &popups, "Shows a pop-up when you unlock an achievement."))
                sh::options::SetAchievementPopups(popups);
            EndRows();
            ImGui::Spacing();
            ImGui::SetCursorPosX(34 * Unit());
            ImGui::BeginChild("##achievements", ImVec2(0, 0), false, ImGuiWindowFlags_NoNav);
            Scroll();
            for (auto& a : list)
            {
                if (auto* icon = AchievementIcon(a.imageId))
                {
                    ImVec4 tint = a.unlocked ? ImVec4(1, 1, 1, 1) : ImVec4(0.35f, 0.35f, 0.35f, 1);
                    ImGui::Image(reinterpret_cast<ImTextureID>(icon), ImVec2(28 * scale, 28 * scale), ImVec2(0, 0),
                                 ImVec2(1, 1), tint);
                    ImGui::SameLine();
                }
                ImGui::BeginGroup();
                bool hide = !a.unlocked && a.secret;
                if (a.unlocked)
                    ImGui::Text("%s  (%uG)", a.name.c_str(), a.gamerscore);
                else
                    ImGui::TextDisabled("%s  (%uG)", hide ? "Secret achievement" : a.name.c_str(), a.gamerscore);
                const std::string& text = a.unlocked ? a.description : a.lockedDescription;
                if (!hide && !text.empty())
                    ImGui::TextDisabled("%s", text.c_str());
                if (a.unlocked && a.unlockTime)
                {
                    std::time_t t = std::time_t(a.unlockTime);
                    char when[32] = {};
                    if (std::tm* tm = std::localtime(&t))
                        std::strftime(when, sizeof(when), "%d %b %Y %H:%M", tm);
                    ImGui::TextDisabled("Unlocked %s", when);
                }
                ImGui::EndGroup();
            }
            ImGui::EndChild();
        }

        static void Scroll()   // the right stick, in the window being drawn
        {
            if (s_padScroll != 0)
                ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + s_padScroll, 0.0f, ImGui::GetScrollMaxY()));
        }

        // Keyboard bindings: click an action, press a key. Right click clears it.
        static void DrawKeyboard()
        {
            namespace kb = sh::keybinds;
            static int capture = -1;
            static bool held[kb::kKeyCount];
            static bool openKeys = false;
            BeginRows("bindings");
            if (RowButton("Key bindings", openKeys ? "Hide" : "Show", "Which key or mouse button does what."))
                openKeys = !openKeys;
            EndRows();
            if (!openKeys)
            {
                capture = -1;
                return;
            }
#if XE_PLATFORM_WIN32
            if (capture >= 0)
            {
                // The first key that goes down after the click (keys already held,
                // like the Enter that pressed the button, don't count).
                for (int k = 0; k < kb::kKeyCount; k++)
                {
                    bool down = (GetAsyncKeyState(kb::kKeys[k].vk) & 0x8000) != 0;
                    if (down && !held[k] && capture >= 0)
                    {
                        sh::options::SetKeyBinding(capture, kb::kKeys[k].name);
                        capture = -1;
                    }
                    held[k] = down;
                }
            }
#endif
            const float indent = 34 * Unit();
            ImGui::Indent(indent);
            if (ImGui::BeginTable("keys", 4, ImGuiTableFlags_SizingFixedFit))
            {
                for (int i = 0; i < kb::kActionCount; i++)
                {
                    if (i % 2 == 0)
                        ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(kb::kActions[i].label);
                    ImGui::TableNextColumn();
                    std::string keys = sh::options::KeyBinding(i);
                    std::string text = capture == i ? "Press a key..." : keys.empty() ? "NONE" : keys;
                    text += "##key" + std::to_string(i);
                    if (ImGui::Button(text.c_str(), ImVec2(ImGui::GetFontSize() * 8.4f, 0)))
                    {
                        capture = capture == i ? -1 : i;
#if XE_PLATFORM_WIN32
                        for (int k = 0; k < kb::kKeyCount; k++)
                            held[k] = (GetAsyncKeyState(kb::kKeys[k].vk) & 0x8000) != 0;
#endif
                    }
                    Stop(i % 2);
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                    {
                        sh::options::SetKeyBinding(i, "NONE");
                        capture = -1;
                    }
                }
                ImGui::EndTable();
            }
            // Mouse buttons: each presses a controller button.
            ImGui::Spacing();
            ImGui::TextDisabled("Mouse buttons");
            if (ImGui::BeginTable("mouse", 4, ImGuiTableFlags_SizingFixedFit))
            {
                for (int b = 0; b < 5; b++)
                {
                    if (b % 2 == 0)
                        ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(kb::kMouseButtons[b].label);
                    ImGui::TableNextColumn();
                    std::string bound = sh::options::MouseBinding(b);
                    int pick = 0;
                    for (int c = 0; c < kb::kPadChoiceCount; c++)
                        if (bound == kb::kPadChoices[c].name)
                            pick = c;
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.4f);
                    std::string id = "##mouse" + std::to_string(b);
                    const bool openList = ImGui::BeginCombo(id.c_str(), kb::kPadChoices[pick].label);
                    if (!openList)
                        Stop(b % 2);
                    else
                    {
                        if (b % 2 == 0)
                            s_stopNow++;   // counted, so the order doesn't shift while the list is open
                        for (int c = 0; c < kb::kPadChoiceCount; c++)
                            if (ImGui::Selectable(kb::kPadChoices[c].label, c == pick))
                                sh::options::SetMouseBinding(b, kb::kPadChoices[c].name);
                        ImGui::EndCombo();
                    }
                }
                ImGui::EndTable();
            }
            if (ImGui::Button("Reset keyboard and mouse to defaults"))
            {
                for (int i = 0; i < kb::kActionCount; i++)
                    sh::options::SetKeyBinding(i, kb::kActions[i].fallback);
                for (int b = 0; b < 5; b++)
                    sh::options::SetMouseBinding(b, kb::kMouseButtons[b].fallback);
                capture = -1;
            }
            Stop();
            ImGui::TextDisabled("Click, then press a key; right click clears. Two keys: splatterhouse.ini key_* = Q, F");
            ImGui::Unindent(indent);
        }

        // Photo mode's controls (bottom left) and messages such as "Screenshot saved"
        // (top middle). Screenshots are taken from the game's output, without these.
        static void DrawPhoto(ImGuiIO& io, float scale)
        {
            std::string toast = sh::photo::Toast();
            auto st = sh::photo::GetStatus();
            if (!st.active && toast.empty())
                return;
            ApplyStyle(scale);
            float em = ImGui::GetFontSize();
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                           ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                                           ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;
            if (!toast.empty())
            {
                ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, em * 1.5f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
                ImGui::SetNextWindowBgAlpha(0.85f);
                ImGui::Begin("##toast", nullptr, flags);
                ImGui::TextUnformatted(toast.c_str());
                ImGui::End();
            }
            if (!st.active)
                return;
            ImGui::SetNextWindowPos(ImVec2(em, io.DisplaySize.y - em), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
            ImGui::SetNextWindowBgAlpha(0.55f);
            ImGui::Begin("##photo", nullptr, flags);
            ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "PHOTO MODE");
            ImGui::SameLine();
            ImGui::TextDisabled("  FOV %.0f%s", st.fov, st.fast ? "  - fast" : "");
            ImGui::Spacing();
            auto row = [](const char* what, const char* keys, const char* pad) {
                ImGui::TextUnformatted(what);
                ImGui::SameLine(ImGui::GetFontSize() * 7);
                ImGui::TextDisabled("%s", keys);
                ImGui::SameLine(ImGui::GetFontSize() * 17);
                ImGui::TextDisabled("%s", pad);
            };
            row("Move", "WASD", "Left stick");
            row("Look", "Mouse", "Right stick");
            row("Up / down", "E / Q", "RB / LB");
            row("Faster", "Hold Shift", "Hold L3");
            row("Zoom in / out", "Left / right click", "RT / LT");
            row(st.hudHidden ? "Show HUD" : "Hide HUD", "Y", "Y");
            row("Screenshot", "Space or F12", "A");
            row("Reset camera", "X", "X");
            row("Exit", "Esc or F5", "B or L3 + R3");
            ImGui::End();
        }

        // Pause menu: "Hold Back to quit to desktop", with the hold's progress.
        static void DrawQuitHint(ImGuiIO& io, float scale)
        {
            float progress = s_quitHold;
            if (progress < 0)
                return;
            ApplyStyle(scale);
            float em = ImGui::GetFontSize();
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - em * 2.5f), ImGuiCond_Always,
                                    ImVec2(0.5f, 1.0f));
            ImGui::SetNextWindowBgAlpha(progress > 0 ? 0.9f : 0.6f);
            ImGui::Begin("##quit", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings);
            // A small "exit door" icon: a frame with an arrow out of it.
            ImDrawList* draw = ImGui::GetWindowDrawList();
            ImVec2 p = ImGui::GetCursorScreenPos();
            float s = em, t = std::max(1.0f, em * 0.09f);
            ImU32 col = ImGui::GetColorU32(progress > 0 ? ImVec4(0.95f, 0.35f, 0.35f, 1.0f) : ImVec4(0.92f, 0.92f, 0.93f, 1.0f));
            draw->AddLine(ImVec2(p.x + s * 0.55f, p.y + s * 0.1f), ImVec2(p.x + s * 0.1f, p.y + s * 0.1f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.1f, p.y + s * 0.1f), ImVec2(p.x + s * 0.1f, p.y + s * 0.9f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.1f, p.y + s * 0.9f), ImVec2(p.x + s * 0.55f, p.y + s * 0.9f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.38f, p.y + s * 0.5f), ImVec2(p.x + s * 0.95f, p.y + s * 0.5f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.75f, p.y + s * 0.3f), ImVec2(p.x + s * 0.95f, p.y + s * 0.5f), col, t);
            draw->AddLine(ImVec2(p.x + s * 0.75f, p.y + s * 0.7f), ImVec2(p.x + s * 0.95f, p.y + s * 0.5f), col, t);
            ImGui::Dummy(ImVec2(s, s));
            ImGui::SameLine();
            auto pads = sh::ConnectedControllers();
            bool keyboard = std::all_of(pads.begin(), pads.end(), [](const std::string& n) { return n.empty(); });
            ImGui::Text("Hold %s to quit to desktop", keyboard ? "Backspace" : "Back");
            if (progress > 0)
            {
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.85f, 0.2f, 0.2f, 1.0f));
                ImGui::ProgressBar(std::min(progress, 1.0f), ImVec2(-FLT_MIN, em * 0.3f), "");
                ImGui::PopStyleColor();
            }
            ImGui::End();
        }

        // ---- Settings window (F1) ----
        // A ring of sections and their option rows; the lit row's explanation is in
        // the hint bar. Anything added that isn't a Row... needs Stop() after it, or
        // the controller can't reach it.

        // The overlay's look; sizes follow the font scale (the text is scaled
        // with FontGlobalScale, which leaves padding and rounding alone).
        static void ApplyStyle(float scale)
        {
            static float applied = 0;
            if (applied == scale)
                return;
            applied = scale;
            ImGuiStyle& st = ImGui::GetStyle();
            st = ImGuiStyle();
            // Square and thin-lined.
            st.WindowRounding = 0;
            st.ChildRounding = 0;
            st.FrameRounding = 0;
            st.PopupRounding = 0;
            st.GrabRounding = 0;
            st.TabRounding = 0;
            st.ScrollbarRounding = 0;
            st.ScrollbarSize = 8;
            st.PopupBorderSize = 1;
            st.WindowBorderSize = 0;
            st.FrameBorderSize = 0;
            st.WindowPadding = ImVec2(14, 12);
            st.FramePadding = ImVec2(8, 4);
            st.ItemSpacing = ImVec2(10, 6);
            st.ItemInnerSpacing = ImVec2(6, 4);
            st.WindowTitleAlign = ImVec2(0.0f, 0.5f);
            ImVec4* c = st.Colors;
            // Black and blood, as the launcher.
            auto rgb = [](int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); };
            const ImVec4 bg = rgb(13, 11, 11, 0.96f), panel = rgb(64, 6, 6, 0.75f), panelHi = rgb(150, 10, 8, 0.9f),
                         accent = rgb(170, 14, 14), accentHi = rgb(232, 46, 38), text = rgb(236, 228, 224),
                         dim = rgb(150, 134, 132);
            c[ImGuiCol_Text] = text;
            c[ImGuiCol_TextDisabled] = dim;
            c[ImGuiCol_WindowBg] = bg;
            c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_PopupBg] = rgb(12, 3, 3, 0.97f);
            c[ImGuiCol_Border] = rgb(90, 28, 28, 0.9f);
            c[ImGuiCol_FrameBg] = panel;
            c[ImGuiCol_FrameBgHovered] = panelHi;
            c[ImGuiCol_FrameBgActive] = panelHi;
            c[ImGuiCol_TitleBg] = bg;
            c[ImGuiCol_TitleBgActive] = bg;
            c[ImGuiCol_TitleBgCollapsed] = bg;
            c[ImGuiCol_CheckMark] = accentHi;
            c[ImGuiCol_SliderGrab] = accent;
            c[ImGuiCol_SliderGrabActive] = accentHi;
            c[ImGuiCol_Button] = panel;
            c[ImGuiCol_ButtonHovered] = panelHi;
            c[ImGuiCol_ButtonActive] = accent;
            c[ImGuiCol_Header] = panel;
            c[ImGuiCol_HeaderHovered] = panelHi;
            c[ImGuiCol_HeaderActive] = accent;
            c[ImGuiCol_Separator] = rgb(78, 34, 34);
            c[ImGuiCol_Tab] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_TabHovered] = panelHi;
            c[ImGuiCol_TabActive] = accent;
            c[ImGuiCol_TabUnfocused] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_TabUnfocusedActive] = accent;
            c[ImGuiCol_PlotHistogram] = accent;
            c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_ScrollbarGrab] = panel;
            c[ImGuiCol_ScrollbarGrabHovered] = panelHi;
            c[ImGuiCol_ScrollbarGrabActive] = accent;
            c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.72f);
            c[ImGuiCol_NavHighlight] = accentHi;   // the controller's cursor
            st.ScaleAllSizes(scale / 1.5f);
        }

        // ---- Painted with launcher/gore.h, as the launcher ----
        static constexpr ImU32 kHot = IM_COL32(255, 34, 20, 255), kBone = IM_COL32(232, 222, 200, 255), kAsh = IM_COL32(196, 186, 172, 255),
                               kPale = IM_COL32(255, 246, 236, 255), kInk = IM_COL32(34, 10, 8, 255), kAmber = IM_COL32(255, 190, 70, 255);
        static constexpr float kRowEm = sh::gore::kRowH / 28;   // an option's height; the menu's text is 28 units tall
        static float Unit() { return ImGui::GetFontSize() / 28; }
        static ImU32 Fade(ImU32 c, float a)
        {
            return (c & ~IM_COL32_A_MASK) | (ImU32(((c >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(a, 0.0f, 1.0f)) << IM_COL32_A_SHIFT);
        }
        static ImFont* PlainFont() { return s_fontPlain ? s_fontPlain : ImGui::GetFont(); }
        static ImFont* HeavyFont() { return s_fontHeavy ? s_fontHeavy : PlainFont(); }
        // ImGui sizes a font by its whole line, Windows (the launcher) by its em: the size
        // that makes the heavy capitals as tall here as there.
        static float HeavySize(float size)
        {
            const ImFontGlyph* h = s_fontHeavy ? s_fontHeavy->FindGlyph('H') : nullptr;
            return h && h->Y1 > h->Y0 ? size * 0.79f * s_fontHeavy->FontSize / (h->Y1 - h->Y0) : size;
        }
        static std::string Upper(const char* text)
        {
            std::string out(text);
            for (auto& c : out)
                if (c >= 'a' && c <= 'z')
                    c -= 32;
            return out;
        }
        static ImVec2 Measure(ImFont* font, float size, const char* text, float wrap = 0)
        {
            return font->CalcTextSizeA(size, FLT_MAX, wrap, text);
        }
        // Lettering with a shadow; y is the middle of its capitals, align 0 left, 0.5 centre, 1 right.
        // Smaller if it is wider than `room`. Returns its width.
        static float Words(ImDrawList* dl, ImFont* font, float size, float x, float y, float room, ImU32 col, const char* text, float align = 0,
                           bool shadow = true)
        {
            if (font == s_fontHeavy)
                size = HeavySize(size);
            float w = Measure(font, size, text).x;
            if (w > room)
                size *= room / w, w = room;
            const ImFontGlyph* h = font->FindGlyph('H');
            const float middle = h ? (h->Y0 + h->Y1) * 0.5f / font->FontSize : 0.5f, d = std::max(1.0f, size * 0.06f);
            const ImVec2 at(x - w * align, y - middle * size);
            if (shadow)
                dl->AddText(font, size, ImVec2(at.x + d, at.y + d), IM_COL32(0, 0, 0, 210), text);
            dl->AddText(font, size, at, col, text);
            return w;
        }
        static void Picture(ImDrawList* dl, const std::unique_ptr<xe::ui::ImmediateTexture>& t, ImVec2 lo, ImVec2 hi, ImU32 col = IM_COL32_WHITE)
        {
            if (t)
                dl->AddImage(reinterpret_cast<ImTextureID>(t.get()), lo, hi, ImVec2(0, 0), ImVec2(1, 1), col);
        }
        // The game's health bar, filled as far as `part`. at: its left end's middle.
        static void Bar(ImVec2 at, float length, float part)
        {
            BloodTextures* art = Blood();
            if (!art || !art->energy)
                return;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float k = length / sh::gore::kBarW, h = sh::gore::kBarH * k, pad = kBarPad * k, lean = h * sh::gore::kBarLean;
            const ImVec2 lo(at.x, at.y - h * 0.5f), hi(at.x + length, at.y + h * 0.5f);
            part = std::clamp(part, 0.0f, 1.0f);
            Picture(dl, art->trough, ImVec2(lo.x - pad, lo.y - pad), ImVec2(hi.x + pad, hi.y + pad));
            const float top = sh::gore::BarEnd(part, length, h, 0), foot = sh::gore::BarEnd(part, length, h, 1);
            dl->AddImageQuad(reinterpret_cast<ImTextureID>(art->energy.get()), lo, ImVec2(lo.x + top, lo.y), ImVec2(lo.x + foot, hi.y), ImVec2(lo.x, hi.y),
                             ImVec2(0, 0), ImVec2(top / length, 0), ImVec2(foot / length, 1), ImVec2(0, 1));
            for (int i = 1; i < 4; i++)
            {
                const float x = lo.x + (length - lean) * i / 4 - 3 * k;
                Picture(dl, art->notch, ImVec2(x, lo.y), ImVec2(x + art->notch->width * k, hi.y), IM_COL32(255, 255, 255, 216));
            }
            const float x = lo.x + (length - lean) * part + lean * 0.5f, w = art->marker->width * k * 0.5f, m = art->marker->height * k * 0.5f;
            Picture(dl, art->marker, ImVec2(x - w, at.y - m), ImVec2(x + w, at.y + m));
        }
        // The scratched frame. Each caller has its own seed, so the scratches keep still.
        static void Scratched(ImDrawList* dl, ImVec2 lo, ImVec2 hi, float k, uint32_t seed)
        {
            for (const auto& s : sh::blood::Frame(lo.x, lo.y, hi.x, hi.y, k, seed))
                dl->AddLine(ImVec2(s.x0, s.y0), ImVec2(s.x1, s.y1), IM_COL32(190, 12, 10, int(s.alpha * 255)), s.width);
            dl->AddRect(ImVec2(lo.x + 5 * k, lo.y + 5 * k), ImVec2(hi.x - 5 * k, hi.y - 5 * k), IM_COL32(176, 140, 136, 190), 0, 0, std::max(1.0f, k));
        }
        static void Arrow(ImDrawList* dl, ImVec2 c, float s, int dir, ImU32 col)
        {
            const ImVec2 tip(c.x + dir * s * 0.6f, c.y), in(c.x - dir * s * 0.25f, c.y);
            const ImVec2 up(c.x - dir * s * 0.6f, c.y - s * 0.75f), low(c.x - dir * s * 0.6f, c.y + s * 0.75f);
            if (dir > 0)
                dl->AddTriangleFilled(up, tip, in, col), dl->AddTriangleFilled(in, tip, low, col);
            else
                dl->AddTriangleFilled(up, in, tip, col), dl->AddTriangleFilled(in, low, tip, col);
        }

        // ---- Options: the name, the value beside it; the chosen one is slashed with blood ----
        static inline ImVec2 s_rowAt;            // the next row's top left
        static inline float s_rowWidth = 0, s_valueX = 0, s_valueW = 0;
        static inline bool s_rowLit = false;
        static inline ImGuiID s_rowId = 0, s_rowFocus = 0, s_rowFocusNext = 0, s_rowFirst = 0;
        static inline bool s_rowSeen = false;   // an option was drawn this frame
        static inline const char* s_rowLabel = "";      // the option being drawn
        static inline std::string s_cursorOn;           // the option under the cursor, for the trace
        static inline std::string s_hint;               // the lit row's help, for the frame at the right

        static bool BeginRows(const char* id)
        {
            ImGui::PushID(id);
            s_rowAt = ImGui::GetCursorScreenPos();
            s_rowWidth = ImGui::GetContentRegionAvail().x;
            return true;
        }
        static void EndRows()
        {
            ImGui::SetCursorScreenPos(s_rowAt);
            ImGui::Dummy(ImVec2(1, 1));
            ImGui::PopID();
        }

        // A row: the label, then the control drawn at the cursor this leaves.
        static void Row(const char* label, const char* help = nullptr)
        {
            const float em = ImGui::GetFontSize(), h = em * kRowEm;
            const ImVec2 lo = s_rowAt, hi(lo.x + s_rowWidth, lo.y + h);
            const float mid = lo.y + h * 0.5f;
            s_rowId = ImGui::GetID(label);
            s_rowLabel = label;
            // One lit row: the controller's, or the mouse's once the mouse moves.
            s_rowLit = ImGui::GetCurrentContext()->NavDisableMouseHover
                           ? s_rowFocus == s_rowId
                           : ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(lo, hi);
            if (s_rowLit && help)
                s_hint = help;
            const float u = Unit();
            s_valueX = lo.x + s_rowWidth * sh::gore::kValueX / sh::gore::kRowW;
            s_valueW = s_rowWidth * sh::gore::kValueW / sh::gore::kRowW;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (BloodTextures* art = s_rowLit ? Blood() : nullptr)
                Picture(dl, art->row, lo, hi);
            const float x = lo.x + 34 * u;
            Words(dl, HeavyFont(), (s_rowLit ? 33 : 30) * u, x, mid, s_valueX - x - 10 * u, s_rowLit ? kPale : kBone, Upper(label).c_str());
            ImGui::SetCursorScreenPos(ImVec2(s_valueX, mid - ImGui::GetFrameHeight() * 0.5f));
            s_rowAt.y = hi.y;
        }
        static void FocusItem()   // the controller's cursor to the item just drawn
        {
            ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
            ImGui::GetCurrentContext()->NavDisableHighlight = false;
            ImGui::GetCurrentContext()->NavDisableMouseHover = true;
        }
        // After an item the controller can stop at; col > 0 is beside the one before.
        static void Stop(int col = 0)
        {
            if (col == 0)
                s_stopNow++;
            if (s_stopWant == s_stopNow && (col == 0 || col == s_colWant))
            {
                FocusItem();
                ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
            }
            if (ImGui::IsItemFocused())
                s_stopOn = s_stopNow, s_colOn = col, s_colsOn = col + 1;
            else if (s_stopOn == s_stopNow)
                s_colsOn = std::max(s_colsOn, col + 1);
        }
        static void RowItem()   // after a row's control: follow the controller's cursor
        {
            Stop();
            if (!s_rowSeen)
            {
                s_rowSeen = true;
                s_rowFirst = s_rowId;
                if (s_focusRow > 0)
                {
                    s_focusRow--;
                    FocusItem();
                }
            }
            if (ImGui::IsItemFocused())
            {
                s_rowFocusNext = s_rowId;
                s_cursorOn = s_rowLabel;
            }
        }
        static int RowStep() { return s_rowFocus == s_rowId ? s_rowStep : 0; }
        static void RowArrows()
        {
            const float u = Unit(), y = s_rowAt.y - sh::gore::kRowH * u * 0.5f;
            const ImU32 col = s_rowLit ? kPale : IM_COL32(150, 22, 18, 255);
            Arrow(ImGui::GetWindowDrawList(), ImVec2(s_valueX + 20 * u, y), 14 * u, -1, col);
            Arrow(ImGui::GetWindowDrawList(), ImVec2(s_valueX + s_valueW - 26 * u, y), 14 * u, 1, col);
        }
        static void RowValue(const char* text)
        {
            const float u = Unit(), y = s_rowAt.y - sh::gore::kRowH * u * 0.5f;
            Words(ImGui::GetWindowDrawList(), PlainFont(), 28 * u, s_valueX + s_valueW * 0.5f, y, s_valueW - 110 * u, s_rowLit ? IM_COL32_WHITE : kAsh, text, 0.5f);
            RowArrows();
        }
        // The mask's eyes: burning for On, hollow for Off.
        static void RowEyes(bool on)
        {
            const float u = Unit(), y = s_rowAt.y - sh::gore::kRowH * u * 0.5f, x = s_valueX + s_valueW * 0.5f, h = 38 * u, w = h * 2.6f;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (BloodTextures* art = Blood())
                Picture(dl, on ? art->eyesOn : art->eyesOff, ImVec2(x - w - 4 * u, y - h * 0.5f), ImVec2(x - 4 * u, y + h * 0.5f));
            Words(dl, PlainFont(), 28 * u, x + 14 * u, y, s_valueW, on ? s_rowLit ? IM_COL32_WHITE : kAmber : s_rowLit ? kPale : IM_COL32(140, 126, 118, 255),
                  on ? "On" : "Off");
            RowArrows();
        }

        static bool RowCheck(const char* label, bool* v, const char* help = nullptr)
        {
            Row(label, help);
            ImGui::PushID(label);
            bool changed = ImGui::InvisibleButton("##v", ImVec2(s_valueW, ImGui::GetFrameHeight()));
            RowItem();
            changed |= RowStep() != 0;
            if (changed)
                *v = !*v;
            RowEyes(*v);
            ImGui::PopID();
            return changed;
        }

        // The arrows step through the choices; the value itself opens the list.
        static bool RowCombo(const char* label, int* index, const char* const* items, int count, const char* help = nullptr)
        {
            Row(label, help);
            ImGui::PushID(label);
            float arrow = ImGui::GetFontSize() * 1.4f, h = ImGui::GetFrameHeight();
            ImVec2 at = ImGui::GetCursorScreenPos();
            int pick = *index;
            ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
            if (ImGui::InvisibleButton("##prev", ImVec2(arrow, h)))
                pick = (pick + count - 1) % count;
            ImGui::SetCursorScreenPos(ImVec2(at.x + s_valueW - arrow, at.y));
            if (ImGui::InvisibleButton("##next", ImVec2(arrow, h)))
                pick = (pick + 1) % count;
            ImGui::PopItemFlag();
            ImGui::SetCursorScreenPos(ImVec2(at.x + arrow, at.y));
            ImGui::SetNextItemWidth(s_valueW - arrow * 2);
            for (int c : { ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_NavHighlight })
                ImGui::PushStyleColor(c, ImVec4(0, 0, 0, 0));
            bool open = ImGui::BeginCombo("##v", "", ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLarge);
            if (!open)
            {
                RowItem();
                if (int step = RowStep())
                    pick = (pick + count + step) % count;
            }
            else
            {
                s_rowFocusNext = s_rowId;
                s_stopOn = ++s_stopNow, s_colOn = 0, s_colsOn = 1;
            }
            ImGui::PopStyleColor(4);
            if (open)
            {
                for (int i = 0; i < count; i++)
                {
                    ImGui::PushID(i);
                    if (ImGui::Selectable(items[i], i == *index))
                        pick = i;
                    if (i == *index)
                        ImGui::SetItemDefaultFocus();
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            bool changed = pick != *index;
            *index = pick;
            RowValue(items[std::clamp(pick, 0, count - 1)]);
            ImGui::PopID();
            return changed;
        }

        // The health bar, the number at its right.
        static bool Slider(const char* id, int* v, int lo, int hi, const char* format = "%d")
        {
            const float u = Unit();
            ImGui::SetNextItemWidth(s_valueW * sh::gore::kBarW / sh::gore::kValueW);
            for (int c : { ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_NavHighlight,
                           ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive })
                ImGui::PushStyleColor(c, ImVec4(0, 0, 0, 0));
            bool changed = ImGui::SliderInt(id, v, lo, hi, "", ImGuiSliderFlags_NoInput);
            ImGui::PopStyleColor(6);
            RowItem();
            if (int step = RowStep())
            {
                *v = std::clamp(*v + step * std::max(1, (hi - lo) / 100), lo, hi);
                changed = true;
            }
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const float y = (a.y + b.y) * 0.5f;
            Bar(ImVec2(a.x, y), b.x - a.x, float(*v - lo) / float(hi - lo));
            char text[32];
            std::snprintf(text, sizeof(text), format, *v);
            Words(ImGui::GetWindowDrawList(), HeavyFont(), 29 * u, s_valueX + s_valueW - 16 * u, y, 130 * u, s_rowLit ? IM_COL32_WHITE : kAsh, text, 1);
            return changed;
        }

        // A button: words on a stroke of blood.
        static bool PaintButton(const char* label)
        {
            const float u = Unit();
            const std::string text = Upper(label);
            const float tw = Measure(HeavyFont(), HeavySize(28 * u), text.c_str()).x;
            const ImVec2 lo = ImGui::GetCursorScreenPos(), sz(tw + 70 * u, 58 * u), hi(lo.x + sz.x, lo.y + sz.y);
            const bool pressed = ImGui::InvisibleButton(label, sz);
            const bool hot = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (BloodTextures* art = Blood())
                Picture(dl, hot ? art->buttonLit : art->button, lo, hi);
            Words(dl, HeavyFont(), 28 * u, (lo.x + hi.x) * 0.5f - 4 * u, (lo.y + hi.y) * 0.5f, sz.x, hot ? IM_COL32_WHITE : kBone, text.c_str(), 0.5f);
            return pressed;
        }
        static bool RowButton(const char* label, const char* button, const char* help = nullptr)
        {
            Row(label, help);
            ImGui::PushID(label);
            // The whole value is the button: the slash already shows it is chosen.
            const bool pressed = ImGui::InvisibleButton("##v", ImVec2(s_valueW, ImGui::GetFrameHeight()));
            RowItem();
            const float u = Unit(), y = s_rowAt.y - sh::gore::kRowH * u * 0.5f, x = s_valueX + s_valueW * 0.5f;
            const std::string word = Upper(button);
            const float half = Measure(HeavyFont(), HeavySize(28 * u), word.c_str()).x * 0.5f + 40 * u;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (BloodTextures* art = s_rowLit ? nullptr : Blood())
                Picture(dl, art->button, ImVec2(x - half + 4 * u, y - 22 * u), ImVec2(x + half + 4 * u, y + 22 * u));
            Words(dl, HeavyFont(), 28 * u, x, y, s_valueW, s_rowLit ? IM_COL32_WHITE : kBone, word.c_str(), 0.5f);
            ImGui::PopID();
            return pressed;
        }

        static void Note(const char* text)
        {
            const float em = ImGui::GetFontSize(), size = em * 0.8f;
            const ImVec2 at(s_rowAt.x + em * 1.9f, s_rowAt.y);
            const float wrap = s_rowWidth - em * 3;
            ImGui::GetWindowDrawList()->AddText(PlainFont(), size, at, IM_COL32(255, 198, 40, 255), text, nullptr, wrap);   // needs attention
            s_rowAt.y += Measure(PlainFont(), size, text, wrap).y + em * 0.3f;
        }

        // A question over the menu, in the scratched frame. End with EndQuestion if it is open.
        static bool BeginQuestion(const char* id)
        {
            const float em = ImGui::GetFontSize();
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em * 1.6f, em * 1.3f));
            ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.0f);
            const bool open = ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                                                                      ImGuiWindowFlags_NoMove);
            ImGui::PopStyleVar(2);
            if (!open)
                return false;
            const ImVec2 a = ImGui::GetWindowPos(), s = ImGui::GetWindowSize();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRectFullScreen();
            Scratched(dl, a, ImVec2(a.x + s.x, a.y + s.y), em / 28, 31);
            dl->PopClipRect();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const std::string title = Upper(id);
            const float wide = Words(dl, HeavyFont(), em * 1.7f, at.x, at.y + em * 0.9f, FLT_MAX, kHot, title.c_str());
            ImGui::Dummy(ImVec2(wide, em * 2.2f));
            return true;
        }
        // Its buttons. The controller starts on Cancel, and B is Cancel (ImGui's own
        // "back" leaves these open).
        static bool EndQuestion(const char* yes)
        {
            ImGui::Dummy(ImVec2(1, ImGui::GetFontSize() * 0.4f));
            const bool agreed = PaintButton(yes);
            ImGui::SameLine();
            const bool cancel = PaintButton("Cancel") || s_padBack;
            ImGui::SetItemDefaultFocus();
            if (agreed || cancel)
            {
                ImGui::CloseCurrentPopup();
                s_stopWant = s_stopCount - 1, s_colWant = s_questionFrom;   // the cursor back to the button that asked
            }
            ImGui::EndPopup();
            return agreed;
        }

#if GAME_FR
        // Jet's look (outfit.cpp): his armour's panels and plates, his skin.
        void TabCharacter()
        {
            ImGui::TextDisabled("Jet Brody's look - changes straight away.");
            ImGui::Spacing();
            if (!BeginRows("character"))
                return;
            {
                static const char* kColours[] = { "Original", "Red", "Blue", "Black", "White", "Green", "Purple", "Pink", "Fire" };
                int suit = sh::options::OutfitColour();
                if (RowCombo("Suit colour", &suit, kColours, 9, "Recolours the red panels on Jet's armour."))
                {
                    sh::options::SetOutfitColour(suit);
                    sh::renderer::RecheckTextures();
                }
                static const char* kShades[] = { "Original", "Darker", "Lighter" };
                int shade = std::min(sh::options::HairColour(), 2);
                if (RowCombo("Plate shade", &shade, kShades, 3, "Darkens or lightens the grey plates of Jet's armour."))
                {
                    sh::options::SetHairColour(shade);
                    sh::renderer::RecheckTextures();
                }
                static const char* kSkin[] = { "Original", "Pale", "Tan", "Brown", "Dark", "Alien green", "Alien blue",
                                               "Alien grey", "Alien purple", "Alien red", "Gold", "Inferno" };
                int skin = sh::options::SkinColour();
                if (RowCombo("Skin colour", &skin, kSkin, 12, "Jet's skin tone (face and head). Inferno: charred, glowing like embers - pairs with the Fire suit."))
                {
                    sh::options::SetSkinColour(skin);
                    sh::renderer::RecheckTextures();
                }
            }
            EndRows();
        }
#endif

        void TabGeneral()
        {
            if (!BeginRows("general"))
                return;
            {
                static const int kIds[] = { 0, 1, 3, 4, 5, 6 };
                static const char* kNames[] = { "Automatic (Windows)", "English", "Deutsch", "Fran\xC3\xA7" "ais",
                                                "Espa\xC3\xB1" "ol", "Italiano" };
                int setting = sh::options::LanguageSetting(), pick = 0;
                for (int i = 0; i < 6; i++)
                    if (kIds[i] == setting)
                        pick = i;
                if (RowCombo("Language", &pick, kNames, 6, "Menus and subtitles; speech stays English. Takes effect at the next start."))
                    sh::options::SetLanguage(kIds[pick]);
            }
#if !GAME_FNC
            {
                static const char* kNames[] = { "Automatic", "Xbox", "PlayStation", "Keyboard / mouse" };
                int pick = sh::options::ButtonPrompts();
                if (RowCombo("Button prompts", &pick, kNames, 4,
#if GAME_FR || GAME_SH
                             "Automatic: keyboard and mouse keys with no controller connected, PlayStation symbols "
                             "with a PlayStation controller, Xbox otherwise. Changes straight away."))
#else
                             "Automatic: keyboard and mouse with no controller connected at startup, PlayStation "
                             "symbols with a PlayStation controller, Xbox otherwise. Takes effect at the next start."))
#endif
                    sh::options::SetButtonPrompts(pick);
            }
#endif
            bool showFps = sh::options::ShowFps();
            if (RowCheck("FPS counter", &showFps, "Shows the frame rate while you play."))
                sh::options::SetShowFps(showFps);
#if GAME_WET
            EndRows();
            TabMusic();
            if (!BeginRows("general2"))
                return;
#endif
            bool skip = sh::options::SkipIntro();
            if (RowCheck("Skip intro movies", &skip, "Straight to the title screen at startup (no logo and legal movies)."))
                sh::options::SetSkipIntro(skip);
            bool backups = sh::options::SaveBackups();
            if (RowCheck("Back up saves at start", &backups,
                         "Each start copies the saves and achievements to game\\hdd\\save-backups; the last 10 are kept."))
                sh::options::SetSaveBackups(backups);
            EndRows();
        }

        // Your music (music.cpp), in the General tab.
        void TabMusic()
        {
            ImGui::Spacing();
            ImGui::TextDisabled("Your music");
            if (!BeginRows("music"))
                return;
            static const char* kModes[] = { "Off (the game's music)", "When the game plays music", "All the time" };
            int mode = sh::options::MusicMode();
            if (RowCombo("Play your songs", &mode, kModes, 3,
                         "Songs from your music folder instead of the game's: a new one each time the game's music "
                         "starts (fading out when it stops), or one after another all the time. Turn the game's own "
                         "music volume down in its Options menu."))
            {
                sh::options::SetMusicMode(mode);
                if (mode)
                    sh::music::Start();
            }
            if (mode)
            {
                int volume = sh::options::MusicVolume(), pick = volume;
                Row("Volume");
                Slider("##musicvol", &pick, 0, 100, "%d%%");
                if (pick != volume)
                    sh::options::SetMusicVolume(pick);
                bool shuffle = sh::options::MusicShuffle();
                if (RowCheck("Shuffle", &shuffle))
                {
                    sh::options::SetMusicShuffle(shuffle);
                    sh::music::Rescan();
                }
                auto st = sh::music::GetStatus();
                Row("Now playing", "Media keys work too: next, previous, play / pause.");
                if (st.tracks == 0)
                    ImGui::TextDisabled("No songs yet - add MP3, M4A, FLAC, WAV or WMA files to the folder");
                else
                    ImGui::TextUnformatted(st.playing ? (st.paused ? ("(paused) " + st.title).c_str() : st.title.c_str())
                                                      : "(waiting for the game's music)");
                Row("");
                if (ImGui::Button("Previous"))
                    sh::music::Previous();
                ImGui::SameLine();
                if (ImGui::Button(st.paused ? "Play" : "Pause"))
                    sh::music::TogglePause();
                ImGui::SameLine();
                if (ImGui::Button("Next"))
                    sh::music::Next();
                Row("Folder", "Change it in the launcher or splatterhouse.ini music_folder.");
                ImGui::TextDisabled("%s (%d songs)", st.folder.c_str(), st.tracks);
                Row("");
                if (ImGui::Button("Open the folder"))
                {
#if XE_PLATFORM_WIN32
                    std::error_code ec;
                    std::filesystem::path folder = std::filesystem::u8path(st.folder);
                    std::filesystem::create_directories(folder, ec);
                    ShellExecuteW(nullptr, L"open", folder.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
                }
                ImGui::SameLine();
                if (ImGui::Button("Look for new songs"))
                    sh::music::Rescan();
            }
            EndRows();
        }

        void TabDisplay()
        {
            if (!BeginRows("display"))
                return;
            bool fullscreen = s_window && s_window->window && s_window->window->IsFullscreen();
            if (RowCheck("Borderless fullscreen", &fullscreen, "Fills the screen. F11 does the same."))
            {
                // Not while painting: switching resizes the swap chain the
                // presenter is drawing into (that crashed in the driver).
                s_window->app->CallInUIThreadDeferred([fullscreen] { s_window->window->SetFullscreen(fullscreen); });
                sh::options::SetFullscreen(fullscreen);
            }
            {
                bool remember = sh::options::RememberWindow();
                if (RowCheck("Remember window", &remember, "The window reopens at the size and position you left it."))
                    sh::options::SetRememberWindow(remember);
            }
            {
                static const char* kNames[] = { "720p (original)", "1440p", "2160p (4K)" };
                int pick = sh::options::ResolutionScale() - 1;
                if (RowCombo("Resolution", &pick, kNames, 3, "The game renders at this resolution; takes effect at the next start."))
                    sh::options::SetResolutionScale(pick + 1);
                if (sh::options::ResolutionScale() != sh::options::RunningResolutionScale())
                    Note("Restart the game to change the resolution.");
            }
#if GAME_DS || GAME_FR
            {
                bool wide = sh::options::Widescreen();
                if (RowCheck("Widescreen / ultrawide", &wide, "Fills 21:9 and 32:9 screens with a wider view in play. Sharpest after a restart."))
                    sh::options::SetWidescreen(wide);
                if (wide)
                {
                    bool hud = sh::options::WidescreenHud();
                    if (RowCheck("HUD in the middle", &hud, "Keeps the HUD and menus 16:9 in the middle of a wider screen."))
                        sh::options::SetWidescreenHud(hud);
                }
            }
#endif
#if GAME_SH
            {
                bool wide = sh::options::Widescreen();
                if (RowCheck("Widescreen / ultrawide", &wide, "Fills 21:9 and 32:9 screens with a wider view. The game is told the screen's shape when it starts."))
                    sh::options::SetWidescreen(wide);
                if (wide != sh::options::RunningWidescreen())
                    Note("Restart the game to change this.");
            }
#endif
#if GAME_WET
            bool wide = sh::options::Widescreen();
            if (RowCheck("Widescreen / ultrawide", &wide, "Fills 21:9 and 32:9 screens with a wider view. Sharpest after a restart."))
                sh::options::SetWidescreen(wide);
            if (wide)
            {
                bool hud = sh::options::WidescreenHud();
                if (RowCheck("HUD in the middle", &hud, "Keeps the HUD and menus 16:9 in the middle of a wider screen."))
                    sh::options::SetWidescreenHud(hud);
            }
            {
                int fov = sh::options::Fov(), pick = fov;
                Row("Field of view", "Horizontal, at 16:9. 90 is the game's own.");
                Slider("##fov", &pick, 60, 130, "%d\xC2\xB0");
                if (pick != fov)
                    sh::options::SetFov(pick);
            }
#endif
#if GAME_SH
            {
                int fov = sh::options::CameraFov(), pick = fov;
                Row("Field of view", "The camera's view, in percent of the game's own (100%). Wider shows more around Rick.");
                Slider("##camfov", &pick, 50, 250, "%d%%");
                if (pick != fov)
                    sh::options::SetCameraFov(pick);
            }
            {
                static const int kCamPresets[] = { 100, 300, 600, 1200, 2400 };
                static const char* kCamNames[] = { "Off (normal)", "Lowest (300%)", "Low (600%)", "Medium (1200%)", "High (2400%)" };
                int speed = sh::options::CameraSpeed(), cur = 0;
                for (int i = 0; i < 5; i++)
                    if (speed >= kCamPresets[i])
                        cur = i;
                int pick = cur;
                if (RowCombo("Camera left / right", &pick, kCamNames, IM_ARRAYSIZE(kCamNames),
                             "Experimental: how fast the right stick turns the camera left and right. Off is the game's own speed."))
                    sh::options::SetCameraSpeed(kCamPresets[pick]);
            }
            {
                int speed = sh::options::CameraSpeedVertical(), pick = speed;
                Row("Camera up / down", "Experimental: how fast the right stick turns the camera up and down, in percent of the game's own (100% = off).");
                Slider("##camspeedv", &pick, 25, 200, "%d%%");
                if (pick != speed)
                    sh::options::SetCameraSpeedVertical(pick);
            }
#endif
#if GAME_DS || GAME_FR
            {
                int fov = sh::options::CameraFov(), pick = fov;
#if GAME_FR
                Row("Field of view", "Horizontal, in degrees at 16:9 (wider screens see more at the sides). 52 is the game's own.");
#else
                Row("Field of view", "The game's camera field of view. 65 is the game's own.");
#endif
                Slider("##camfov", &pick, 50, 110, "%d\xC2\xB0");
                if (pick != fov)
                    sh::options::SetCameraFov(pick);
            }
#endif

            bool vsync = sh::options::Vsync();
            if (RowCheck("V-Sync", &vsync, "No tearing. Turn off for G-Sync / FreeSync. Takes effect at the next start."))
                sh::options::SetVsync(vsync);
            EndRows();
        }

#if GAME_SH
        // Cheats (sh_cheats.cpp; the same tick boxes as the launcher's Cheats).
        void TabCheats()
        {
            if (!BeginRows("cheats"))
                return;
            bool god = sh::options::GodMode();
            if (RowCheck("God mode", &god, "Rick takes no damage. Works at once."))
                sh::options::SetGodMode(god);
            EndRows();
        }
#endif

#if GAME_DS
        // Fracture's own settings (ds_cvars.cpp), applied at startup.
        void TabGame()
        {
            if (!BeginRows("game"))
                return;
            bool fx30 = sh::options::Effects30();
            if (RowCheck("Effects at 30 FPS", &fx30,
                         "Above 30 FPS: sparks and other particle effects (the glaive hitting walls) update 30 times a second, "
                         "as the game was made for. Off: every frame (can flash on screen at high frame rates)."))
                sh::options::SetEffects30(fx30);
            for (int i = 0; i < sh::gamesettings::SwitchCount(); i++)
            {
                bool on = sh::gamesettings::SwitchOn(i);
                if (RowCheck(sh::gamesettings::SwitchLabel(i), &on, sh::gamesettings::SwitchHelp(i)))
                    sh::gamesettings::SetSwitch(i, on);
            }
            if (sh::gamesettings::SwitchesNeedRestart())
                Note("Restart the game to apply these changes.");
            EndRows();
        }
#endif

        void TabGraphics()
        {
            if (!BeginRows("graphics"))
                return;
            int aa = sh::options::Antialiasing(), aaPick = aa;
            int filter = sh::options::Filter(), filterPick = filter;
            int sharp = sh::options::Sharpness(), sharpPick = sharp;
            {
                static const char* kNames[] = { "Off", "FXAA", "FXAA (extreme)", "SMAA (sharper)" };
                RowCombo("Anti-aliasing", &aaPick, kNames, 4, "Smooths jagged edges. SMAA keeps the picture sharpest.");
            }
            {
                static const char* kNames[] = { "Bilinear", "AMD CAS (sharpen)", "AMD FSR (upscale)", "NVIDIA NIS (upscale)" };
                RowCombo("Scaling", &filterPick, kNames, 4, "How the image is scaled to the window or screen.");
            }
            if (filterPick == 3)
            {
                Row("NIS sharpness", "How much NVIDIA NIS sharpens the picture.");
                Slider("##nis", &sharpPick, 0, 100, "%d%%");
                if (s_nisUnsupported)
                    Note("NIS needs the Direct3D 12 renderer; AMD FSR is used instead.");
            }
            if (aaPick != aa || filterPick != filter || sharpPick != sharp)
            {
                sh::options::SetAntialiasing(aaPick);
                sh::options::SetFilter(filterPick);
                sh::options::SetSharpness(sharpPick);
                ApplyPostProcessing();
            }
            {
                int b = sh::options::Brightness(), c = sh::options::Contrast(), g = sh::options::Gamma(),
                    sat = sh::options::Saturation();
                int nb = b, nc = c, ng = g, ns = sat;
                Row("Brightness", "0 is the game's own.");
                Slider("##brightness", &nb, -50, 50, "%d");
                Row("Contrast", "100% is the game's own.");
                Slider("##contrast", &nc, 50, 150, "%d%%");
                Row("Gamma", "100% is the game's own.");
                Slider("##gamma", &ng, 50, 150, "%d%%");
                Row("Colour", "100% is the game's own. 0% is black and white.");
                Slider("##saturation", &ns, 0, 200, "%d%%");
                if (nb != b || nc != c || ng != g || ns != sat)
                {
                    sh::options::SetColour(nb, nc, ng, ns);
                    ApplyPostProcessing();
                }
                int sf = sh::options::ScreenFilter(), sfs = sh::options::ScreenFilterStrength();
                int nsf = sf, nsfs = sfs;
                static const char* kFilters[] = { "Off", "Gritty grain", "Horror (drained, blood red kept)", "Comic (high contrast)",
                                                  "Old film (sepia)", "CRT" };
                RowCombo("Screen filter", &nsf, kFilters, 6, "A look laid over the final picture. The menus here are not affected.");
                if (nsf != 0)
                {
                    Row("Filter strength", "How strong the screen filter is.");
                    Slider("##filterstrength", &nsfs, 0, 100, "%d%%");
                }
                if (nsf != sf || nsfs != sfs)
                {
                    sh::options::SetScreenFilter(nsf, nsfs);
                    ApplyPostProcessing();
                }
                if (nb != 0 || nc != 100 || ng != 100 || ns != 100)
                {
                    if (RowButton("Picture", "Reset", "Brightness, contrast, gamma and colour back to the game's own."))
                    {
                        sh::options::SetColour(0, 100, 100, 100);
                        ApplyPostProcessing();
                    }
                }
            }
#if GAME_WET
            {
                int grain = sh::options::FilmGrain(), pick = grain;
                Row("Film grain");
                Slider("##grain", &pick, 0, 100, "%d%%");
                if (pick != grain)
                {
                    sh::options::SetFilmGrain(pick);
                    ApplyPostProcessing();
                }
            }
            {
                int outfit = sh::options::OutfitColour();
                static const char* kOutfits[] = { "Original", "Red", "Blue", "Black", "White", "Green", "Purple", "Pink" };
                if (RowCombo("Rubi's outfit", &outfit, kOutfits, 8, "Recolours her top and leather trousers (her skin, tattoos and hair stay as they are)."))
                {
                    sh::options::SetOutfitColour(outfit);
                    sh::renderer::RecheckTextures();
                }
                int hair = sh::options::HairColour();
                static const char* kHair[] = { "Original", "Blonde", "Platinum", "Red", "Pink", "Blue", "Purple", "Green", "Brown" };
                if (RowCombo("Rubi's hair", &hair, kHair, 9, "Recolours her hair."))
                {
                    sh::options::SetHairColour(hair);
                    sh::renderer::RecheckTextures();
                }
            }
#endif
            bool aniso = sh::options::AnisotropicFiltering();
            if (RowCheck("16x texture filtering", &aniso, "Sharper floors and walls seen at an angle; costs very little."))
            {
                sh::options::SetAnisotropicFiltering(aniso);
                ApplyPostProcessing();
            }
#if GAME_WET
            bool blur = sh::options::MotionBlur(), dof = sh::options::DepthOfField(), shake = sh::options::CameraShake();
            if (RowCheck("Motion blur", &blur, "Off is also a little faster on slower graphics cards."))
                sh::options::SetMotionBlur(blur);
            if (RowCheck("Depth of field", &dof, "Off is also a little faster on slower graphics cards."))
                sh::options::SetDepthOfField(dof);
            if (RowCheck("Camera shake", &shake, "Including the shaky film effect that goes with it."))
                sh::options::SetCameraShake(shake);
            bool borders = sh::options::HideBorders();
            if (RowCheck("Hide screen-edge frame", &borders, "The dark vignette / cinematic frame at the edges of the screen."))
                sh::options::SetHideBorders(borders);
#endif
            EndRows();
        }

        void TabPerformance()
        {
            if (!BeginRows("performance"))
                return;
            {
                // Choices, then "Custom" with a slider for any other rate.
                static const int kRates[] = { 30, 40, 60, 120, 144, 165, 240, 360 };
                int fps = sh::options::ConfiguredFps();
                char monitor[40];
                std::snprintf(monitor, sizeof(monitor), "Match monitor (%d Hz)", sh::options::MonitorRefreshRate());
                const char* names[] = { monitor, "30 (original)", "40 (handheld)", "60", "120", "144", "165", "240", "360", "Custom" };
                static bool custom = false;
                int index = 9;
                if (fps == 0)
                    index = 0;
                for (int i = 0; i < 8; i++)
                    if (fps == kRates[i])
                        index = i + 1;
                if (custom)
                    index = 9;
                if (RowCombo("Frame rate", &index, names, 10, "The game's own speed is 30 FPS; higher rates keep game time correct."))
                {
                    custom = index == 9;
                    if (index == 0)
                        sh::options::SetFps(0);
                    else if (index <= 8)
                        sh::options::SetFps(kRates[index - 1]);
                }
                if (index == 9)
                {
                    int rate = fps ? fps : sh::options::MonitorRefreshRate(), pick = rate;
                    Row("Custom rate", "Any frame rate from 30 to 360 FPS.");
                    Slider("##rate", &pick, 30, 360, "%d FPS");
                    if (pick != rate)
                        sh::options::SetFps(pick);
                }
                int running = sh::options::Fps(), wanted = fps ? fps : sh::options::MonitorRefreshRate();
                if (running != wanted)
                {
                    char text[80];
                    std::snprintf(text, sizeof(text), "A video or cutscene is playing: %d FPS until it ends.", running);
                    Note(text);
                }
            }
            bool videoMode = sh::options::VideoMode();
            if (RowCheck("Videos at 30 FPS", &videoMode, "Avoids flicker in the game's videos."))
                sh::options::SetVideoMode(videoMode);
#if GAME_WET
            bool cutsceneFps = sh::options::CutsceneFps30();
            if (RowCheck("Cutscenes at 30 FPS", &cutsceneFps, "In-game cutscenes as on the console, which keeps speech in sync."))
                sh::options::SetCutsceneFps30(cutsceneFps);
#endif
            bool asyncShaders = sh::options::AsyncShaders();
            if (RowCheck("Don't wait for shaders", &asyncShaders,
                         "Less stutter the first time something is drawn; an object may appear a moment late instead."))
            {
                sh::options::SetAsyncShaders(asyncShaders);
                ApplyPostProcessing();
            }
#if GAME_WET
            bool refresh = sh::options::RefreshGpuMemory();
            if (RowCheck("Refresh GPU memory every frame", &refresh, "Uploads buffers to the GPU again every frame. Only for testing graphics glitches; costs speed."))
            {
                sh::options::SetRefreshGpuMemory(refresh);
                xe::gpu::d3d12::sh_refresh_memory_every_frame = refresh;
            }
            bool rov = sh::options::Rov();
            if (RowCheck("ROV render path (restart)", &rov,
                         "Emulates the console's video memory without render target copies. Can be faster or slower: compare FPS. Needs a restart."))
                sh::options::SetRov(rov);
#endif
#if !(GAME_FNC || GAME_DS || GAME_FR)
            // Fracture: always off (options.cpp - fighter flicker).
            bool adaptive = sh::options::AdaptiveWatch();
            if (RowCheck("Fast memory tracking", &adaptive, "Turn off if textures or models glitch."))
                sh::options::SetAdaptiveWatchOption(adaptive);
#endif
#if GAME_WET
            bool gpuWait = sh::options::GpuWait();
            if (RowCheck("Low-CPU GPU wait", &gpuWait, "The render thread sleeps while it waits for the GPU instead of spinning."))
                sh::options::SetGpuWait(gpuWait);
#endif
            EndRows();
        }

        void TabControls()
        {
            auto pads = sh::ConnectedControllers();
            bool any = false;
            ImGui::Dummy(ImVec2(1, 4 * Unit()));
            for (size_t i = 0; i < pads.size(); i++)
                if (!pads[i].empty())
                {
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 34 * Unit());
                    ImGui::TextDisabled("Player %zu", i + 1);
                    ImGui::SameLine();
                    ImGui::TextUnformatted(pads[i].c_str());
                    any = true;
                }
            if (!any)
            {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 34 * Unit());
                ImGui::TextDisabled("No controller connected - keyboard and mouse");
            }
            ImGui::Spacing();
            if (BeginRows("controls"))
            {
                bool vibration = sh::options::Vibration();
                if (RowCheck("Vibration", &vibration, "Controller rumble."))
                    sh::options::SetVibration(vibration);
#if GAME_DS
                bool god = sh::options::GodMode();
                if (RowCheck("God mode", &god, "For testing: the game's own cheat - you take no damage."))
                    sh::options::SetGodMode(god);
                bool ammo = sh::options::InfiniteAmmo();
                if (RowCheck("Infinite ammo", &ammo, "For testing: the game's own cheat."))
                    sh::options::SetInfiniteAmmo(ammo);
#endif
                bool aim = sh::options::MouseAim();
                if (RowCheck("Mouse aim", &aim, "The mouse turns the camera and aims. F1 or Alt+Tab frees the cursor."))
                    sh::options::SetMouseAim(aim);
                int sens = sh::options::MouseSensitivity(), pick = sens;
                Row("Mouse sensitivity", "How far the camera turns when the mouse moves.");
                Slider("##sens", &pick, 1, 200);
                if (pick != sens)
                    sh::options::SetMouseSensitivity(pick);
                bool invert = sh::options::MouseInvertY();
                if (RowCheck("Invert mouse Y", &invert, "Moving the mouse up looks down."))
                    sh::options::SetMouseInvertY(invert);
#if GAME_DS || GAME_FR
                bool native = sh::options::MouseNative();
                if (RowCheck("Native mouse look", &native,
                             "The mouse turns the camera directly by an angle (no stick dead zone, acceleration or "
                             "turn speed limit). Off: the mouse acts as the right stick."))
                    sh::options::SetMouseNative(native);
#endif
#if GAME_WET
                bool native = sh::options::MouseNative();
                if (RowCheck("Native mouse look", &native,
                             "The mouse turns the third-person camera directly by an angle (no stick dead zone, curve "
                             "or speed limit). Off: the mouse goes through the right stick, as the game's own "
                             "camera expects."))
                    sh::options::SetMouseNative(native);
                bool direct = sh::options::MouseDirect();
                if (RowCheck("Direct mouse aim", &direct, "Outside the normal third-person camera (turrets, vehicles, menus): turns by how far the mouse moves, with no stick speed limit. Off: the mouse acts as a stick there."))
                    sh::options::SetMouseDirect(direct);
#endif
                EndRows();
            }
            ImGui::Spacing();
            DrawKeyboard();
        }

        void DrawSettings(ImGuiIO& io, float scale)
        {
            // As the launcher, with the game showing where Rick stands there: the sections
            // down the left on cracked stone, the open one's name over them, its options on
            // a dark slab, help on a strip of bone. Laid out for 1920 x 1080 (launcher/gore.h)
            // and scaled to fit the window.
            namespace gore = sh::gore;
            const float k = std::min(io.DisplaySize.x / 1920, io.DisplaySize.y / 1080), em = 28 * k;
            const ImVec2 origin((io.DisplaySize.x - 1920 * k) * 0.5f, (io.DisplaySize.y - 1080 * k) * 0.5f);
            auto at = [&](float x, float y) { return ImVec2(origin.x + x * k, origin.y + y * k); };
            ApplyStyle(em / 11);
            const float before = io.FontGlobalScale;
            io.FontGlobalScale = s_fontRegular ? em / kOverlayFontPx : em / 10;
            ImGui::PushFont(PlainFont());
            BloodTextures* art = Blood();

            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(io.DisplaySize);
            // Focus on opening, and after a controller press only if nothing has focus
            // (taking it every press closed an open drop-down list).
            if (!s_settingsShown || (s_padFocus && !ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow)))
                ImGui::SetNextWindowFocus();   // so the controller drives this window
            s_padFocus = false;
            if (!s_settingsShown)
            {
                s_focusSection = io.BackendFlags & ImGuiBackendFlags_HasGamepad ? 3 : 0;
                s_focusRow = 0;
            }
            s_settingsShown = true;
            s_menuClose = false;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            bool visible = ImGui::Begin("Splatterhouse Recompiled###settings", nullptr,
                                        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
                                            ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings);
            ImGui::PopStyleVar();
            if (!visible)
            {
                ImGui::End();
                ImGui::PopFont();
                io.FontGlobalScale = before;
                return;
            }

            struct Section { const char* name; const char* hint; std::function<void()> draw; };
            const Section sections[] = {
                { "General", "Language, button prompts and saves.", [&] { TabGeneral(); } },
                { "Display", "Window, resolution, field of view and camera.", [&] { TabDisplay(); } },
                { "Graphics", "Anti-aliasing, scaling and the look of the picture.", [&] { TabGraphics(); } },
#if GAME_FR
                { "Character", "Jet Brody's look.", [&] { TabCharacter(); } },
#endif
#if GAME_DS
                { "Game", "The game's own settings.", [&] { TabGame(); } },
#endif
                { "Performance", "Frame rate and shader loading.", [&] { TabPerformance(); } },
                { "Controls", "Controller, mouse and keyboard.", [&] { TabControls(); } },
#if GAME_SH
                { "Cheats", "God mode.", [&] { TabCheats(); } },
#endif
                { "Achievements", "What you have unlocked so far.", [&] { DrawAchievements(k * 1.6f); } },
            };
            constexpr int count = int(std::size(sections));
            static_assert(count == kSectionCount);
            s_tabCount = count;
            if (s_tabRequest >= 0)   // LB / RB
                s_tabCurrent = s_tabRequest;
            s_tabRequest = -1;
            s_tabCurrent = std::clamp(s_tabCurrent, 0, count - 1);
            s_hint.clear();
            s_rowFocus = s_rowFocusNext;
            s_rowFocusNext = 0;
            s_rowSeen = false;
            s_stopNow = -1;
            s_stopOn = -1;

            // The buttons of what is being used: the Button prompts option, or on
            // automatic the connected controller's own, or the keyboard's.
            const int prompts = sh::options::ButtonPrompts();   // 0 automatic, 1 Xbox, 2 PlayStation, 3 keyboard
            sh::HostPadState held;
            const bool pad = prompts != 3 && sh::OverlayPadState(held);
            bool ps = prompts == 2;
            if (prompts == 0)
                for (auto& name : sh::ConnectedControllers())
                    ps |= name.find("PS") != std::string::npos || name.find("Dual") != std::string::npos;

            // ---- The game behind, darkened, and the page over it ----
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 end = io.DisplaySize;
            dl->AddRectFilledMultiColor(ImVec2(0, 0), end, IM_COL32(4, 0, 0, 235), IM_COL32(20, 0, 0, 120), IM_COL32(16, 0, 0, 215), IM_COL32(4, 0, 0, 235));
            if (art && art->page)
            {
                auto page = [&](float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) {   // units; u, v: units of the page
                    dl->AddImage(reinterpret_cast<ImTextureID>(art->page.get()), at(x0, y0), at(x1, y1), ImVec2(u0 / kPageW, v0 / kPageH),
                                 ImVec2(u1 / kPageW, v1 / kPageH));
                };
                // On wider or taller screens the stone goes on, mirrored.
                const float side = std::min(origin.x / k, 640.0f), above = std::min(origin.y / k, 300.0f), below = std::min(origin.y / k, 64.0f);
                page(0, 0, kPageW, kPageH, 0, 0, kPageW, kPageH);
                if (side > 0)
                    page(-side, 0, 0, kPageH, side, 0, 0, kPageH);
                if (above > 0)
                    page(0, -above, 640, 0, 0, above, 640, 0);
                if (below > 0)
                    page(0, kPageH, kPageW, kPageH + below, 0, kPageH, kPageW, kPageH - below);
            }

            // ---- The sections ----
            Words(dl, HeavyFont(), 30 * k, at(gore::kHeadX + 4, 0).x, at(0, 52).y, FLT_MAX, kBone, "SPLATTERHOUSE RECOMPILED");
            s_sectionLit = -1;
            for (int i = 0; i < count; i++)
            {
                const ImVec2 lo = at(gore::kListX, gore::kListY + gore::kListPitch * i), hi(lo.x + gore::kListW * k, lo.y + gore::kListPitch * k);
                ImGui::SetCursorScreenPos(lo);
                ImGui::PushID(i);
                if (ImGui::InvisibleButton("section", ImVec2(hi.x - lo.x, hi.y - lo.y)))
                {
                    s_tabRequest = i;
                    if (io.NavVisible)   // picked with a controller: on to its options
                        s_focusRow = 2;
                }
                if (s_focusSection > 0 && i == s_tabCurrent)
                {
                    s_focusSection--;
                    FocusItem();
                }
                const bool focus = ImGui::IsItemFocused() && io.NavVisible, hot = ImGui::IsItemHovered() || focus;
                if (focus)
                    s_sectionLit = i;
                ImGui::PopID();
                if (hot)
                    s_hint = sections[i].hint;
                const std::string name = Upper(sections[i].name);
                const float mid = (lo.y + hi.y) * 0.5f;
                if (i == s_tabCurrent)
                {
                    if (art)
                    {
                        Picture(dl, focus ? art->tabLit : art->tab, ImVec2(lo.x, lo.y + k), ImVec2(lo.x + 614 * k, lo.y + 77 * k));
                        Picture(dl, art->eyesOn, ImVec2(lo.x + 40 * k, mid - 22 * k), ImVec2(lo.x + 118 * k, mid + 8 * k));
                    }
                    Words(dl, HeavyFont(), 50 * k, lo.x + 142 * k, mid - 7 * k, 440 * k, kPale, name.c_str());
                }
                else
                    Words(dl, HeavyFont(), 42 * k, lo.x + 62 * k, mid - 4 * k, 540 * k, hot ? kHot : kBone, name.c_str());
            }
            // The open one's name.
            if (art && art->heads[s_tabCurrent])
            {
                const auto& head = art->heads[s_tabCurrent];
                const ImVec2 lo = at(gore::kHeadX - s_headPlace[s_tabCurrent].left, gore::kHeadY - s_headPlace[s_tabCurrent].middle);
                Picture(dl, head, lo, ImVec2(lo.x + head->width * k, lo.y + head->height * k));
            }
            else
                Words(dl, HeavyFont(), 150 * k, at(gore::kHeadX, 0).x, at(0, gore::kHeadY).y, 800 * k, kHot, Upper(sections[s_tabCurrent].name).c_str());

            // ---- The options ----
            ImGui::SetCursorScreenPos(at(gore::kRowX, gore::kRowY));
            ImGui::PushID(s_tabCurrent);   // each section keeps its own scroll position
            if (ImGui::BeginChild("options", ImVec2(gore::kRowW * k, (gore::kPanelH - 12) * k), false, ImGuiWindowFlags_NavFlattened))
            {
                Scroll();
                sections[s_tabCurrent].draw();
            }
            s_focusRow = s_rowSeen ? s_focusRow : 0;
            ImGui::EndChild();
            ImGui::PopID();

            // ---- What the chosen option does ----
            {
                const char* hint = s_hint.empty() ? sections[s_tabCurrent].hint : s_hint.c_str();
                const float wrap = gore::kHelpText * k, x = at(gore::kHelpX + gore::kHelpIn, 0).x, y = at(0, gore::kHelpY + gore::kHelpH * 0.5f).y;
                float size = 26 * k;
                if (Measure(PlainFont(), size, hint).x <= wrap)
                    Words(dl, PlainFont(), size, x, y, wrap, kInk, hint, 0, false);
                else
                {
                    size = 21 * k;
                    while (size > 12 * k && Measure(PlainFont(), size, hint, wrap).y > 56 * k)
                        size -= k * 0.5f;
                    dl->AddText(PlainFont(), size, ImVec2(x, y - Measure(PlainFont(), size, hint, wrap).y * 0.5f), kInk, hint, nullptr, wrap);
                }
            }

            // ---- The foot ----
            ImGui::SetCursorScreenPos(at(36, 983));
            if (PaintButton("Reset to defaults"))
                ImGui::OpenPopup("Reset all options?"), s_questionFrom = 0;
            Stop(0);
            ImGui::SameLine(0, 14 * k);
            if (PaintButton("Handheld preset"))
                ImGui::OpenPopup("Use the handheld preset?"), s_questionFrom = 1;
            Stop(1);
            ImGui::SameLine(0, 14 * k);
            if (PaintButton("Quit to desktop"))
                ImGui::OpenPopup("Quit Splatterhouse?"), s_questionFrom = 2;
            Stop(2);
            s_stopCount = s_stopNow + 1;
            s_stopWant = -1;
            {
                ImFont* words = HeavyFont();
                ImFont* bold = s_fontBold ? s_fontBold : ImGui::GetFont();
                const float size = 27 * k, r = 17 * k, middle = at(0, gore::kFootY + 14).y;
                float px = at(1880, 0).x;
                enum Shape { Letter, Circle, Cross };
                // Right to left: the word, then its button. Returns true if it was clicked.
                auto prompt = [&](const char* id, const char* letter, const char* word, ImU32 col, Shape shape) {
                    const float ww = Measure(words, HeavySize(size), word).x, kw = shape == Letter && std::strlen(letter) > 1 ? 46 * k : r * 2;
                    const ImVec2 lo(px - ww - kw - 10 * k, middle - 22 * k);
                    ImGui::SetCursorScreenPos(lo);
                    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
                    const bool clicked = ImGui::InvisibleButton(id, ImVec2(px - lo.x, 44 * k));
                    ImGui::PopItemFlag();
                    Words(dl, words, size, px - ww, middle, FLT_MAX, ImGui::IsItemHovered() ? kHot : kBone, word);
                    const ImVec2 c(lo.x + kw * 0.5f, middle);
                    const float line = std::max(1.5f, 3 * k), s = 7 * k;
                    if (kw > r * 2)
                        dl->AddRectFilled(ImVec2(lo.x, middle - 15 * k), ImVec2(lo.x + kw, middle + 15 * k), IM_COL32(72, 64, 64, 255), 7 * k);
                    else
                    {
                        dl->AddCircleFilled(c, r, IM_COL32(16, 10, 10, 255), 32);
                        dl->AddCircle(c, r - line * 0.5f, shape == Letter ? col : IM_COL32(112, 104, 108, 255), 32, line);
                    }
                    if (shape == Circle)
                        dl->AddCircle(c, 8 * k, col, 24, line);
                    else if (shape == Cross)
                    {
                        dl->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), col, line);
                        dl->AddLine(ImVec2(c.x + s, c.y - s), ImVec2(c.x - s, c.y + s), col, line);
                    }
                    else
                    {
                        const float ks = 20 * k;
                        dl->AddText(bold, ks, ImVec2(c.x - Measure(bold, ks, letter).x * 0.5f, middle - ks * 0.53f), kw > r * 2 ? kBone : col, letter);
                    }
                    px = lo.x - 34 * k;
                    return clicked;
                };
                if (pad)
                {
                    s_menuClose |= prompt("back", "B", "Back", ps ? IM_COL32(246, 112, 108, 255) : IM_COL32(226, 58, 48, 255), ps ? Circle : Letter);
                    prompt("select", "A", "Select", ps ? IM_COL32(142, 184, 246, 255) : IM_COL32(74, 186, 78, 255), ps ? Cross : Letter);
                    prompt("sections", ps ? "R1" : "RB", "Section", kBone, Letter);
                    px += 24 * k;
                    prompt("sections2", ps ? "L1" : "LB", "", kBone, Letter);
                }
                else
                    s_menuClose |= prompt("back", "F1", "Close", kBone, Letter);
                const float vs = 17 * k;
                Words(dl, PlainFont(), vs, at(1880, 0).x, at(0, 1060).y, FLT_MAX, IM_COL32(150, 134, 130, 220), SH_VERSION, 1);
            }

            if (BeginQuestion("Reset all options?"))
            {
                ImGui::TextUnformatted("Every option goes back to its default.");
                ImGui::TextDisabled("Kept: key and mouse bindings, fullscreen and monitor,\nresolution, anti-aliasing and scaling.");
                if (EndQuestion("Reset"))
                {
                    sh::options::ResetDefaults();
                    ApplyPostProcessing();
                }
            }
            if (BeginQuestion("Use the handheld preset?"))
            {
                ImGui::TextUnformatted("For handheld PCs (Ryzen Z1 Extreme and similar):");
                ImGui::TextDisabled("720p upscaled with AMD FSR, FXAA, 40 FPS, V-Sync on,\nshaders built before play.");
                ImGui::TextDisabled("The resolution and V-Sync change at the next start.");
                if (EndQuestion("Apply"))
                {
                    sh::options::ApplyHandheldPreset();
                    ApplyPostProcessing();
                }
            }
            if (BeginQuestion("Quit Splatterhouse?"))
            {
                ImGui::TextUnformatted("Progress since the last checkpoint will be lost.");
                if (EndQuestion("Quit"))
                {
                    sh::renderer_host::Log("Quit to desktop (settings)");
                    sh::renderer_host::ExitProcess();
                }
            }
            // SH_MENU_TRACE=1: log where the cursor is whenever it moves (tests).
            static const bool trace = std::getenv("SH_MENU_TRACE") != nullptr;
            if (trace)
            {
                static std::string last;
                std::string now = std::string(sections[s_tabCurrent].name) + " / " +
                                  (s_rowFocusNext ? "option " + s_cursorOn : s_sectionLit >= 0 ? std::string("sections")
                                   : s_stopOn >= 0 && s_stopOn == s_stopCount - 1 ? "foot " + std::to_string(s_colOn)
                                   : s_stopOn >= 0 ? "line " + std::to_string(s_stopOn) + "." + std::to_string(s_colOn)
                                   : ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) ? std::string("pop-up") : std::string("elsewhere"));
                if (now != last)
                    sh::renderer_host::Log(("F1 cursor: " + now).c_str());
                last = now;
            }
            ImGui::End();
            ImGui::PopFont();
            io.FontGlobalScale = before;
            if (s_menuClose)
                s_overlayOpen = false;
        }

        double fps_ = 0;
        uint32_t fpsFrames_ = 0;
        std::chrono::steady_clock::time_point fpsStart_ = std::chrono::steady_clock::now();
    };

    // UI thread: make sure the overlay dialog exists if anything needs drawing.
    void UpdateOverlay()
    {
        if (!s_imgui)
            return;
        if (!s_overlay && (!s_splashDone || s_overlayOpen || sh::options::ShowFps() || PopupPending() || s_quitHold >= 0 ||
                           sh::photo::Active() || !sh::photo::Toast().empty()))
            s_overlay = new OverlayDialog(s_imgui.get());
    }

    // UI thread, after the presenter is attached.
    void SetUpOverlay()
    {
        auto* presenter = s_graphics->presenter();
        s_immediateDrawer = s_graphics->provider()->CreateImmediateDrawer();
        if (!s_immediateDrawer)
        {
            sh::renderer_host::Log("Renderer: no immediate drawer - settings overlay unavailable");
            return;
        }
        s_immediateDrawer->SetPresenter(presenter);
        s_imgui = std::make_unique<xe::ui::ImGuiDrawer>(s_window->window.get(), 64);
        PaintBlood();
        LoadOverlayFonts(s_imgui->GetIO());   // before the font texture is built
        s_imgui->SetPresenterAndImmediateDrawer(presenter, s_immediateDrawer.get());
        ApplyPostProcessing();
        if (sh::options::Fullscreen())
            s_window->app->CallInUIThreadDeferred([] { s_window->window->SetFullscreen(true); });
        UpdateOverlay();
    }
#endif

    // F8 burst capture: every newly presented frame for the next 48 frames, kept in
    // memory while capturing (so saving doesn't slow the capture), then written as

    // SH_PASS_PROBE_AT=<seconds>: at that time, switch off each drawing pass
    // (by shader) in turn for a few frames and measure the centre column of the
    // picture - for the dark line down the middle at 1440p / 4K. One line per
    // pass in splatterhouse.log ("PASS PROBE: ..."); the pass whose removal takes the
    // line away is the one that makes it. Stand still while it runs (~20 s).
    struct ProbeMetric { double centre = 0, control = 0, mean = 0; bool ok = false; };

    ProbeMetric MeasureCentre()
    {
        ProbeMetric m;
        xe::ui::Presenter* presenter = s_graphics ? s_graphics->presenter() : nullptr;
        xe::ui::RawImage img;
        if (!presenter || !presenter->CaptureGuestOutput(img) || img.width < 64 || img.height < 8)
            return m;
        auto lum = [&](uint32_t x, uint32_t y) {
            const uint8_t* p = img.data.data() + y * img.stride + x * 4;
            return (p[0] + p[1] + p[2]) / 3.0;
        };
        uint32_t c = img.width / 2 - 1, k = img.width / 2 - 41;
        double sc = 0, sk = 0, sm = 0;
        for (uint32_t y = 0; y < img.height; y++)
        {
            sc += lum(c, y) - (lum(c - 1, y) + lum(c + 1, y)) / 2;
            sk += lum(k, y) - (lum(k - 1, y) + lum(k + 1, y)) / 2;
            sm += lum(c + 20, y);
        }
        m.centre = sc / img.height;
        m.control = sk / img.height;
        m.mean = sm / img.height;
        m.ok = true;
        return m;
    }

    void WaitSwaps(uint32_t n)
    {
        auto* cp = s_graphics ? s_graphics->command_processor() : nullptr;
        if (!cp)
            return;
        uint32_t start = cp->sh_swap_count();
        auto t0 = std::chrono::steady_clock::now();
        while (cp->sh_swap_count() - start < n && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    void PassProbeThread(void*)
    {
        char text[256];
        {
            std::lock_guard lock(xe::gpu::sh_shaders_lock);
            xe::gpu::sh_shaders_seen.clear();
        }
        xe::gpu::sh_collect_shaders = true;
        WaitSwaps(3);
        xe::gpu::sh_collect_shaders = false;
        std::vector<std::pair<uint64_t, uint32_t>> shaders;
        {
            std::lock_guard lock(xe::gpu::sh_shaders_lock);
            shaders.assign(xe::gpu::sh_shaders_seen.begin(), xe::gpu::sh_shaders_seen.end());
        }
        std::snprintf(text, sizeof(text), "PASS PROBE: %zu shaders in use", shaders.size());
        sh::renderer_host::Log(text);
        for (int i = 0; i < 3; i++)
        {
            WaitSwaps(2);
            ProbeMetric m = MeasureCentre();
            std::snprintf(text, sizeof(text), "PASS PROBE: nothing skipped: centre %.2f (control %.2f, brightness %.0f)",
                          m.centre, m.control, m.mean);
            sh::renderer_host::Log(text);
        }
        for (auto& [hash, count] : shaders)
        {
            xe::gpu::sh_skip_shader = hash;
            WaitSwaps(4);
            ProbeMetric m = MeasureCentre();
            xe::gpu::sh_skip_shader = 0;
            std::snprintf(text, sizeof(text),
                          "PASS PROBE: skip %016llX (%u draws in 3 frames): centre %.2f (control %.2f, brightness %.0f)",
                          (unsigned long long)hash, count, m.centre, m.control, m.mean);
            sh::renderer_host::Log(text);
            WaitSwaps(2);
        }
        sh::renderer_host::Log("PASS PROBE: done");
    }

    // frames/burst_<run>_<index>_swap<count>.png.
    std::atomic<bool> s_burstRunning{ false };

    void BurstThread(void*)
    {
        static int run = 0;
        run++;
        struct Shot { uint32_t swap; xe::ui::RawImage image; };
        sh::renderer_host::StartWatchTrace();
        std::vector<Shot> shots;
        uint32_t last = 0xFFFFFFFF;
        // SH_BURST_FRAMES=<n> (default 48) and SH_BURST_SCALE=<1..4> (each
        // frame shrunk by that factor, so a long burst at 4K fits in memory:
        // 360 frames at 2 = 1920x1080, about 3 GB while capturing).
        size_t wantFrames = 48;
        if (const char* v = std::getenv("SH_BURST_FRAMES"))
            wantFrames = std::clamp<size_t>(size_t(std::atoi(v)), 1, 2000);
        uint32_t scale = 1;
        if (const char* v = std::getenv("SH_BURST_SCALE"))
            scale = std::clamp<uint32_t>(uint32_t(std::atoi(v)), 1, 4);
        auto start = std::chrono::steady_clock::now();
        auto limit = std::chrono::seconds(10 + wantFrames / 15);
        while (shots.size() < wantFrames && std::chrono::steady_clock::now() - start < limit)
        {
            auto* cp = s_graphics ? s_graphics->command_processor() : nullptr;
            xe::ui::Presenter* presenter = s_graphics ? s_graphics->presenter() : nullptr;
            uint32_t swap = cp ? cp->sh_swap_count() : 0;
            if (!presenter || swap == last)
            {
                std::this_thread::sleep_for(std::chrono::microseconds(500));
                continue;
            }
            last = swap;
            sh::renderer_host::TraceEvent('C', swap, uint32_t(shots.size()));
            Shot shot{ swap, {} };
            if (presenter->CaptureGuestOutput(shot.image) && shot.image.width)
            {
                if (scale > 1)
                {
                    // Box filter down to width/scale x height/scale, still RGBA.
                    xe::ui::RawImage& src = shot.image;
                    uint32_t w = src.width / scale, h = src.height / scale;
                    std::vector<uint8_t> out(size_t(w) * h * 4);
                    uint32_t n = scale * scale;
                    for (uint32_t y = 0; y < h; y++)
                        for (uint32_t x = 0; x < w; x++)
                            for (uint32_t c = 0; c < 3; c++)
                            {
                                uint32_t sum = 0;
                                for (uint32_t dy = 0; dy < scale; dy++)
                                {
                                    const uint8_t* row = src.data.data() + size_t(y * scale + dy) * src.stride;
                                    for (uint32_t dx = 0; dx < scale; dx++)
                                        sum += row[(x * scale + dx) * 4 + c];
                                }
                                out[(size_t(y) * w + x) * 4 + c] = uint8_t(sum / n);
                            }
                    src.data = std::move(out);
                    src.width = w;
                    src.height = h;
                    src.stride = w * 4;
                }
                shots.push_back(std::move(shot));
            }
        }
        std::error_code ec;
        std::filesystem::create_directories("frames", ec);
        {
            char traceName[64];
            std::snprintf(traceName, sizeof(traceName), "frames/burst_%d_trace.txt", run);
            sh::renderer_host::StopWatchTrace(traceName);
        }
        for (size_t i = 0; i < shots.size(); i++)
        {
            auto& img = shots[i].image;
            // RawImage is RGBA (alpha ignored); stb wants tightly packed RGB.
            std::vector<uint8_t> rgb(size_t(img.width) * img.height * 3);
            for (uint32_t y = 0; y < img.height; y++)
                for (uint32_t x = 0; x < img.width; x++)
                    std::memcpy(&rgb[(size_t(y) * img.width + x) * 3], img.data.data() + y * img.stride + x * 4, 3);
            char name[96];
            std::snprintf(name, sizeof(name), "frames/burst_%d_%02zu_swap%u.png", run, i, shots[i].swap);
            stbi_write_png(name, int(img.width), int(img.height), 3, rgb.data(), int(img.width) * 3);
        }
        char text[128];
        std::snprintf(text, sizeof(text), "Renderer: F8 burst %d: saved %zu frames to frames\\burst_%d_*.png", run, shots.size(), run);
        sh::renderer_host::Log(text);
        s_burstRunning = false;
    }

    // Snapshots of the guest output (what the GPU produced, before the window):
    // with SH_SNAPSHOTS=1, one every 5 s for the first 2 minutes into "frames/", each logged
    // with its average brightness, to tell rendering problems from presentation
    // problems. SH_DUMP_FRAMES=<folder> / SH_DUMP_INTERVAL=<ms> dump continuously.
    void DumpThread(void*)
    {
        const char* env = std::getenv("SH_DUMP_FRAMES");
        std::filesystem::path dir = env ? env : "frames";
        int interval = std::getenv("SH_DUMP_INTERVAL") ? std::atoi(std::getenv("SH_DUMP_INTERVAL")) : (env ? 1000 : 5000);
        int limit = env ? 1 << 30 : 24;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        for (int n = 0; n < limit; n++)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(interval));
            xe::ui::Presenter* presenter = s_graphics ? s_graphics->presenter() : nullptr;
            xe::ui::RawImage image;
            if (!presenter || !presenter->CaptureGuestOutput(image) || !image.width)
            {
                char text[96];
                std::snprintf(text, sizeof(text), "Renderer: snapshot %d: no guest output yet", n);
                sh::renderer_host::Log(text);
                continue;
            }
            char name[64];
            std::snprintf(name, sizeof(name), "frame_%05d.ppm", n);
            FILE* f = std::fopen((dir / name).string().c_str(), "wb");
            uint64_t sum = 0;
            std::vector<uint8_t> row(size_t(image.width) * 3);
            if (f)
                std::fprintf(f, "P6\n%u %u\n255\n", image.width, image.height);
            for (uint32_t y = 0; y < image.height; y++)
            {
                const uint8_t* src = image.data.data() + y * image.stride;
                for (uint32_t x = 0; x < image.width; x++)
                {
                    std::memcpy(&row[x * 3], src + x * 4, 3);
                    sum += src[x * 4] + src[x * 4 + 1] + src[x * 4 + 2];
                }
                if (f)
                    std::fwrite(row.data(), 1, row.size(), f);
            }
            if (f)
                std::fclose(f);
            if (const char* probe = std::getenv("SH_PROBE_PHYS"))  // "addr:len,addr:len" (hex)
            {
                std::string spec(probe);
                for (size_t p = 0; p < spec.size();)
                {
                    size_t e = spec.find(',', p);
                    if (e == std::string::npos) e = spec.size();
                    unsigned a = 0, l = 0;
                    std::sscanf(spec.substr(p, e - p).c_str(), "%x:%x", &a, &l);
                    uint64_t t = 0; unsigned nz = 0;
                    for (unsigned i = 0; i < l; i++) { uint8_t b = s_memory->TranslatePhysical(a)[i]; t += b; nz += b != 0; }
                    if (std::getenv("SH_PROBE_SAVE"))
                    {
                        char fn[64];
                        std::snprintf(fn, sizeof(fn), "probe_%08X_%d.bin", a, n);
                        if (FILE* pf = std::fopen((dir / fn).string().c_str(), "wb"))
                        {
                            std::fwrite(s_memory->TranslatePhysical(a), 1, l, pf);
                            std::fclose(pf);
                        }
                    }
                    char line[160];
                    std::snprintf(line, sizeof(line), "Renderer: probe %08X+%X: sum %llu, nonzero bytes %u", a, l, (unsigned long long)t, nz);
                    sh::renderer_host::Log(line);
                    p = e + 1;
                }
            }
            if (std::getenv("SH_PROBE_FETCH"))
            {
                auto& r = s_graphics->register_file()->values;
                char line[200];
                std::snprintf(line, sizeof(line), "Renderer: RB_COLOR_MASK %08X RB_COLOR_INFO %08X RB_BLENDCONTROL0 %08X RB_COLORCONTROL %08X RB_MODECONTROL %08X SQ_PS_CONST %08X",
                              r[0x2104], r[0x2001], r[0x2201], r[0x2202], r[0x2208], r[0x2181]);
                sh::renderer_host::Log(line);
            }
            if (std::getenv("SH_PROBE_FETCH"))
                for (uint32_t c : { 0u, 1u, 2u, 3u, 254u, 255u })
                {
                    const float* v = reinterpret_cast<const float*>(&s_graphics->register_file()->values[0x4000 + (256 + c) * 4]);
                    char line[160];
                    std::snprintf(line, sizeof(line), "Renderer: ps c%u = %g %g %g %g", c, v[0], v[1], v[2], v[3]);
                    sh::renderer_host::Log(line);
                }
            if (std::getenv("SH_PROBE_FETCH"))
                for (uint32_t t = 0; t < 4; t++)
                {
                    const uint32_t* v = &s_graphics->register_file()->values[0x4800 + t * 6];
                    char line[160];
                    std::snprintf(line, sizeof(line), "Renderer: tf%u = %08X %08X %08X %08X %08X %08X", t, v[0], v[1], v[2], v[3], v[4], v[5]);
                    sh::renderer_host::Log(line);
                }
            char text[160];
            std::snprintf(text, sizeof(text), "Renderer: snapshot %d: %ux%u guest output, average brightness %.1f/255 (%s)", n,
                          image.width, image.height, double(sum) / (3.0 * image.width * image.height),
                          (dir / name).string().c_str());
            sh::renderer_host::Log(text);
        }
    }
}

namespace sh::renderer
{
    bool Enabled()
    {
        const char* e = std::getenv("SH_RENDERER");
        return !(e && e[0] == '0');
    }

    bool Running() { return s_running.load(); }

    std::string s_shaderCacheRoot;
    void SetShaderCacheRoot(const std::string& path) { s_shaderCacheRoot = path; }

    bool Start(uint8_t* membase, uint32_t titleId)
    {
        // In-world button prompts (prompts.cpp) are redrawn as draws first read them.
        // (WET and Fracture - its button icons are textures in memory too, see
        // prompts.cpp. Not Conan: nothing to redraw there, and the check costs a
        // few percent of the GPU thread's time on every draw.)
        if (GAME_WET || GAME_FR || GAME_SH)
        xe::gpu::sh_texture_seen = [](uint32_t phys, uint8_t* data, uint32_t format, uint32_t w, uint32_t h,
                                       bool tiled, uint32_t endian, uint32_t pitch, uint32_t mipPhys,
                                       uint8_t* mipData, uint32_t mipSize, uint32_t baseSize) {
            sh::renderer_host::WorldTextureSeen(phys, data, format, w, h, tiled, endian, pitch, mipPhys, mipData,
                                                 mipSize, baseSize);
        };
        if (s_running)
            return true;
        cvars::log_to_stdout = false;
        {
            // The last run's GPU log is kept as xenia_gpu_prev.log (as splatterhouse.log).
            std::error_code ec;
            if (std::filesystem::exists("xenia_gpu.log", ec))
                std::filesystem::rename("xenia_gpu.log", "xenia_gpu_prev.log", ec);
        }
        cvars::log_file = "xenia_gpu.log";
        // Present from the window's thread on WM_PAINT (Xenia's most conservative mode).
        cvars::host_present_from_non_ui_thread = false;
        if (const char* dir = std::getenv("SH_DUMP_SHADERS"))
            cvars::dump_shaders = dir;
        // Warnings and errors only by default: at the info level Xenia logs every
        // texture upload and shader, megabytes a minute.
        cvars::log_level = 1;
        // Rendering resolution: the game's 1280x720 times the option's scale.
        cvars::draw_resolution_scale_x = int32_t(s_resolutionScale);
        cvars::draw_resolution_scale_y = int32_t(s_resolutionScale);
        cvars::texture_cache_memory_limit_render_to_texture = 64;
        // Fracture binds textures whose fetch constants have the "invalid"
        // type: Xenia skipped them (and logged a warning per draw, hundreds of
        // thousands a session). Xenia Canary now uses them by default.
        cvars::gpu_allow_invalid_fetch_constants = (GAME_FNC || GAME_DS || GAME_FR);
        // EDRAM emulation: render targets (Xenia's default on NVIDIA/AMD) or
        // rasterizer-ordered views, which need no render target copies.
#if SH_HAVE_D3D12
        cvars::render_target_path_d3d12 = sh::options::Rov() ? "rov" : "";
        if (const char* path = std::getenv("SH_RENDER_PATH"))
            cvars::render_target_path_d3d12 = path;
#endif
        // V-Sync option: no tearing (otherwise frames are shown at once, for VRR).
#if SH_HAVE_D3D12
        cvars::d3d12_allow_variable_refresh_rate_and_tearing = !sh::options::Vsync();
#endif
        cvars::vulkan_allow_present_mode_immediate = !sh::options::Vsync();
        // Widescreen: the 16:9 frame is shown stretched across the wider screen
        // (with the game's view widened to match), so render more columns to keep
        // it sharp: X scale = Y scale x how much wider than 16:9 the screen is.
        if (float wide = ScreenAspect() / (16.0f / 9.0f); sh::options::Widescreen() && wide > 1.01f)
        {
            int x = int(std::ceil(float(s_resolutionScale) * wide - 0.1f));
            cvars::draw_resolution_scale_x = std::clamp(x, int(s_resolutionScale), 6);
            char text[128];
            std::snprintf(text, sizeof(text), "Renderer: widescreen %.2f:1 - rendering at %dx%d", ScreenAspect(),
                          1280 * cvars::draw_resolution_scale_x, 720 * cvars::draw_resolution_scale_y);
            sh::renderer_host::Log(text);
        }
        // Texture memory: Xenia's defaults (384 MB soft, 768 MB hard) are for 720p;
        // at 1440p / 4K the render-to-texture targets grow with the scale squared
        // and textures got destroyed while still being drawn (surfaces flashing
        // black). Up to 2 GB soft / 4 GB hard, but within about half of the
        // card's video memory, so a 4 GB card doesn't spill into system memory
        // (which shows up as stutter).
        {
            gpu_info::Info gpu = gpu_info::Query();
            uint32_t soft, hard;
            gpu_info::TextureCacheLimits(gpu, cvars::draw_resolution_scale_x, cvars::draw_resolution_scale_y,
                                         uint32_t(cvars::texture_cache_memory_limit_render_to_texture), soft, hard);
            cvars::texture_cache_memory_limit_soft = soft;
            cvars::texture_cache_memory_limit_hard = hard;
            char text[256];
            std::snprintf(text, sizeof(text),
                          "Renderer: %s, %llu MB video memory (%llu MB available to the game); texture cache %u / %u MB",
                          gpu.found ? gpu.name.c_str() : "graphics card unknown", (unsigned long long)gpu.dedicatedMB,
                          (unsigned long long)gpu.budgetMB, soft, hard);
            sh::renderer_host::Log(text);
        }
        if (const char* level = std::getenv("SH_GPU_LOG_LEVEL"))
            cvars::log_level = std::atoi(level);
        xe::InitializeLogging("xenia_gpu");
        // SH_CVARS="name=value;name=value": any of Xenia's settings, for testing
        // (values as in a Xenia config file: true, 2, "text").
        if (const char* list = std::getenv("SH_CVARS"))
        {
            std::string toml(list);
            for (auto& ch : toml)
                if (ch == ';')
                    ch = '\n';
            try
            {
                std::istringstream in(toml);
                auto table = cpptoml::parser(in).parse();
                for (auto& [name, value] : *table)
                {
                    auto it = cvar::ConfigVars ? cvar::ConfigVars->find(name) : decltype(cvar::ConfigVars->end()){};
                    if (cvar::ConfigVars && it != cvar::ConfigVars->end())
                    {
                        it->second->LoadConfigValue(value);
                        sh::renderer_host::Log(("SH_CVARS: " + name + " = " + it->second->config_value()).c_str());
                    }
                    else
                        sh::renderer_host::Log(("SH_CVARS: no setting called " + name).c_str());
                }
            }
            catch (const std::exception& e)
            {
                sh::renderer_host::Log((std::string("SH_CVARS: couldn't read it: ") + e.what()).c_str());
            }
        }

        uint8_t* physical = renderer_host::PhysicalHostView();
        if (!physical)
            return false;
        s_memory = std::make_unique<xe::Memory>(membase, physical);
        renderer_host::SetPhysicalWriteCallback(OnPhysicalWrite);
#if GAME_DS
        // Fracture's final scene pass (MultiGradeFinalScenePass: the 1280x720
        // scene, bloom and colour grading drawn to the frame, from an F9 trace);
        // the draws after it in a frame are the HUD and menus, kept 16:9 in the
        // middle of a wider screen. No border rectangles here. Film grain stays
        // at 100% (the film_grain option is off for Fracture), so its
        // constant isn't touched.
        xe::gpu::sh_grain_ps_hash = 0x029708117BD45251ull;
        xe::gpu::sh_border_ps_hash = 1;   // (none)
#endif
#if GAME_FR
        // Fracture's final composite (F9 trace in play, 2026-12-05): the opaque
        // full-screen pass that combines the 1280x720 scene, the bloom and the
        // colour-grading lookup into the frame. The draws after it in a frame
        // are the HUD (the reload reticle first), kept 16:9 in the middle of a
        // wider screen by "HUD in the middle". No border rectangles. SH_GRAIN_PS
        // below still overrides it for testing.
        xe::gpu::sh_grain_ps_hash = 0x06E3D217F7E3183Cull;
        xe::gpu::sh_border_ps_hash = 1;
#endif
        // Diagnostics: SH_SKIP_SHADER=<hash> never draws that shader (as the
        // Shift+F9 pass probe does one at a time), e.g. to see behind a layer.
        if (const char* v = std::getenv("SH_SKIP_SHADER"))
            xe::gpu::sh_skip_shader = std::strtoull(v, nullptr, 16);
        // Diagnostics: which shader / constant the film grain slider scales.
        if (const char* v = std::getenv("SH_GRAIN_PS"))
            xe::gpu::sh_grain_ps_hash = std::strtoull(v, nullptr, 16);
        if (const char* v = std::getenv("SH_GRAIN_CONST"))   // "<constant><component>", e.g. 14x
        {
            uint32_t c = uint32_t(std::atoi(v));
            const char* comp = v;
            while (*comp >= '0' && *comp <= '9')
                comp++;
            uint32_t k = *comp == 'y' ? 1 : *comp == 'z' ? 2 : *comp == 'w' ? 3 : 0;
            xe::gpu::sh_grain_const = (256 + c) * 4 + k;
        }
        xe::gpu::sh_film_grain = float(options::FilmGrain()) / 100.0f;
        xe::gpu::sh_force_aniso = options::AnisotropicFiltering();
#if SH_HAVE_D3D12
        xe::gpu::d3d12::sh_async_pipelines = options::AsyncShaders();
        xe::gpu::d3d12::sh_refresh_memory_every_frame = options::RefreshGpuMemory();
        // Render-to-texture results the CPU reads (Fracture recolours
        // fighters' clothing on the GPU, then reads it): read back into guest
        // memory. SH_READBACK_RESOLVE=0/1 overrides.
        {
            // Fracture turns it on only while it recolours kit (fnc_game.cpp):
            // reading every resolve back corrupted game memory now and then.
            int readback = 0;
            if (const char* v = std::getenv("SH_READBACK_RESOLVE"))
                readback = std::atoi(v);
            xe::gpu::d3d12::sh_readback_resolve = readback;
        }
        // Occlusion queries: Xenia answers them with a fixed sample count.
        // SH_OCCLUSION_SAMPLES=<n> sets it (diagnostics: the Fracture camera).
        if (const char* v = std::getenv("SH_OCCLUSION_SAMPLES"))
            cvars::query_occlusion_fake_sample_count = std::atoi(v);
        // Fracture's camera decides where to go from occlusion queries (how
        // much of each fighter it can see): with a fixed answer it swung out to
        // the crowd near the ropes. They're measured on the host GPU instead
        // (D3D12; SH_REAL_OCCLUSION=0/1 overrides).
        // Fracture's shadow maps are 24-bit float depth: converted from the
        // host's 32-bit depth only at resolve time, characters' self-shadowing
        // flickered (worse with resolution scaling). Rounded to the guest's
        // precision in the pixel shaders instead. SH_DEPTH24_PS=0/1 overrides.
        {
            // (Fight Night and Dark Sector; Fracture uses Xenia's default - these
            // settings were copied over from Fight Night.)
            bool ps = GAME_FNC || GAME_DS;
            if (const char* v = std::getenv("SH_DEPTH24_PS"))
                ps = std::atoi(v) != 0;
            cvars::depth_float24_convert_in_pixel_shader = ps;
            // Rounding to nearest (SH_DEPTH24_ROUND=1) eased the last flicker
            // on necks at 4K but broke the camera again (its visibility checks
            // came back 0 more often): truncated, as Xenia does by default.
            bool round = false;
            if (const char* v = std::getenv("SH_DEPTH24_ROUND"))
                round = std::atoi(v) != 0;
            cvars::depth_float24_round = round;
        }
        // As FNC Reborn (another Fracture port) sets it: Fracture's 2x MSAA
        // emulated with 4x samples rather than the host's own 2x pattern.
        // SH_NATIVE_2X_MSAA=0/1 overrides.
        if (GAME_FNC || GAME_DS)   // Fracture: Xenia's default
            cvars::native_2x_msaa = false;
        xe::gpu::sh_rt_no_edram_wrap = GAME_FNC || GAME_DS;   // Fracture: Xenia's default
        if (const char* v = std::getenv("SH_RT_NO_EDRAM_WRAP"))
            xe::gpu::sh_rt_no_edram_wrap = std::atoi(v) != 0;
        if (const char* v = std::getenv("SH_NATIVE_2X_MSAA"))
            cvars::native_2x_msaa = std::atoi(v) != 0;
        // Not Fracture: it uses Xenia's fixed answer, as Xenia does (the setting
        // had been copied from Fight Night, whose camera needs it).
        xe::gpu::sh_real_occlusion = GAME_FNC || GAME_DS;
        if (const char* v = std::getenv("SH_REAL_OCCLUSION"))
            xe::gpu::sh_real_occlusion = std::atoi(v);
        // Skipping render target copies back to an unchanged target: right for
        // WET, but in Conan, with resolution scaling, it now and then shows a
        // stale (black) frame - about once a second.
        xe::gpu::sh_rt_copy_skip = GAME_WET;
        xe::gpu::d3d12::sh_brightness = options::Brightness();
        xe::gpu::d3d12::sh_contrast = options::Contrast();
        xe::gpu::d3d12::sh_gamma = options::Gamma();
        xe::gpu::d3d12::sh_saturation = options::Saturation();
        xe::gpu::d3d12::sh_screen_filter = options::ScreenFilter();
        xe::gpu::d3d12::sh_screen_filter_strength = options::ScreenFilterStrength();
        xe::gpu::d3d12::sh_preload_pipelines = options::ShaderPreload();
#endif
        xe::gpu::sh_gpu_progress = renderer_host::GpuProgress;
        xe::gpu::sh_log_hook = [](const char* text) { renderer_host::Log(text); };
        xe::gpu::sh_register_sync_hook = [] { renderer_host::RequestRegisterSync(); };
        s_processor = std::make_unique<xe::cpu::Processor>(s_memory.get());
        s_kernel = std::make_unique<xe::kernel::KernelState>(titleId);
        xe::ui::WindowedAppContext* appContext = nullptr;
#if XE_PLATFORM_WIN32
        if (!std::getenv("SH_HEADLESS"))
        {
            s_window = new GameWindow();
            if (s_window->Open())
                appContext = s_window->app.get();
            else
                renderer_host::Log("Renderer: could not open the game window; running without one");
        }
#endif
        // SH_GPU=d3d12 | vulkan. Direct3D 12 is Xenia's most complete backend and
        // the default on Windows; Vulkan is the fallback (and the only one on Linux).
        std::string want = std::getenv("SH_GPU") ? std::getenv("SH_GPU") : "";
        for (auto& ch : want) ch = char(std::tolower((unsigned char)ch));
        xe::X_STATUS status = xe::X_STATUS(0xC0000001);
#if SH_HAVE_D3D12
        if (want != "vulkan")
        {
            s_backend = "Direct3D 12";
            s_graphics = std::make_unique<xe::gpu::d3d12::D3D12GraphicsSystem>();
            status = s_graphics->Setup(s_processor.get(), s_kernel.get(), appContext, true);
            if (XFAILED(status))
            {
                renderer_host::Log("Renderer: Direct3D 12 initialisation failed (see xenia_gpu.log); trying Vulkan");
                s_graphics.reset();
            }
        }
#endif
        if (!s_graphics)
        {
            s_backend = "Vulkan";
            s_graphics = std::make_unique<xe::gpu::vulkan::VulkanGraphicsSystem>();
            status = s_graphics->Setup(s_processor.get(), s_kernel.get(), appContext, true);
        }
        if (XFAILED(status))
        {
            renderer_host::Log("Renderer: Vulkan initialisation failed (see xenia_gpu.log); using the stand-in GPU");
            s_graphics.reset();
            return false;
        }
#if XE_PLATFORM_WIN32
        if (appContext && s_graphics->presenter())
        {
            appContext->CallInUIThreadSynchronous([] {
                s_window->window->SetPresenter(s_graphics->presenter());
                SetUpOverlay();
            });
            renderer_host::StartThread(&GameWindow::RepaintThread, s_window, "Repaint");
        }
#endif
        s_running = true;
        char text[160];
        std::snprintf(text, sizeof(text), "Renderer: Xenia GPU emulation on %s started (%s)", s_backend, s_graphics->name().c_str());
        renderer_host::Log(text);
        // Shader / pipeline cache: everything the game has used is saved and, on
        // later runs, rebuilt before the first frame instead of when first drawn.
        if (!s_shaderCacheRoot.empty())
        {
            auto started = std::chrono::steady_clock::now();
            s_graphics->InitializeShaderStorage(std::filesystem::path(s_shaderCacheRoot), titleId, true);
            double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            bool background = false;
#if SH_HAVE_D3D12
            background = xe::gpu::d3d12::sh_async_pipelines && !xe::gpu::d3d12::sh_preload_pipelines;
#endif
            std::snprintf(text, sizeof(text), "Renderer: shader cache in %s loaded in %.1f s%s", s_shaderCacheRoot.c_str(), seconds,
                          background ? " (pipelines finish building in the background: see xenia_gpu.log)" : "");
            renderer_host::Log(text);
        }
        // Guest output snapshots are for testing only: one every 5 s, written next to
        // the exe, filled players' drives (several GB). SH_SNAPSHOTS=1 turns on the
        // first 2 minutes' worth, SH_DUMP_FRAMES=<folder> dumps continuously.
        if (std::getenv("SH_SNAPSHOTS") || std::getenv("SH_DUMP_FRAMES"))
            renderer_host::StartThread(DumpThread, nullptr, "Frame dump");
        return true;
    }

    void SetInterruptCallback(uint32_t callback, uint32_t userData)
    {
        if (s_graphics)
            s_graphics->SetInterruptCallback(callback, userData);
    }

    void InitializeRingBuffer(uint32_t physicalAddress, uint32_t sizeLog2)
    {
        if (s_graphics)
            s_graphics->InitializeRingBuffer(physicalAddress, sizeLog2);
    }

    void EnableReadPointerWriteBack(uint32_t physicalAddress, uint32_t blockSizeLog2)
    {
        if (s_graphics)
            s_graphics->EnableReadPointerWriteBack(physicalAddress, blockSizeLog2);
    }

    void UpdateWritePointer(uint32_t value)
    {
        if (s_graphics)
        {
            if (std::getenv("SH_GPU_INVALIDATE_ALL"))   // diagnostic: bypass write watches
                OnPhysicalWrite(0, 0x20000000);
            // SH_DRAW_TRACE_AT=<seconds>: trace two frames' draws at that time.
            static const double traceAt = [] {
                const char* v = std::getenv("SH_DRAW_TRACE_AT");
                return v ? std::atof(v) : -1.0;
            }();
            static const auto t0 = std::chrono::steady_clock::now();
            static bool traced = false;
            if (traceAt >= 0 && !traced &&
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() >= traceAt)
            {
                traced = true;
                RequestDrawTrace(2);
            }
            static const double probeAt = [] {
                const char* v = std::getenv("SH_PASS_PROBE_AT");
                return v ? std::atof(v) : -1.0;
            }();
            static bool probed = false;
            if (probeAt >= 0 && !probed &&
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() >= probeAt)
            {
                probed = true;
                os::StartThread(PassProbeThread, nullptr, 1 << 20);
            }
            s_graphics->command_processor()->UpdateWritePointer(value);
        }
    }

    void WriteRegister(uint32_t index, uint32_t value)
    {
        if (!s_graphics || index >= xe::gpu::RegisterFile::kRegisterCount)
            return;
        auto& regs = *s_graphics->register_file();
        regs.values[index] = value;
        // Scratch registers written by the CPU are written back like the CP's own.
        if (index >= xe::gpu::XE_GPU_REG_SCRATCH_REG0 && index <= xe::gpu::XE_GPU_REG_SCRATCH_REG7)
        {
            uint32_t n = index - xe::gpu::XE_GPU_REG_SCRATCH_REG0;
            if ((1u << n) & regs.values[xe::gpu::XE_GPU_REG_SCRATCH_UMSK])
                xe::store_and_swap<uint32_t>(
                    s_memory->TranslatePhysical(regs.values[xe::gpu::XE_GPU_REG_SCRATCH_ADDR] + n * 4), value);
        }
    }

    void SetVsyncRate(double hz)
    {
        if (hz < 1)
            hz = 1;
        xe::gpu::sh_vsync_hz = uint32_t(hz + 0.5);
        xe::gpu::sh_vsync_period_ns = int64_t(1e9 / hz);
        // One present per vblank (above 30 FPS): a late frame goes out at once
        // instead of waiting a whole extra vblank. SH_NO_ADAPTIVE_VBLANK=1 turns it off.
        static const bool off = std::getenv("SH_NO_ADAPTIVE_VBLANK") != nullptr;
        // WET only: tuned for one vblank per frame (Conan waits for two).
        xe::gpu::sh_adaptive_vblank = GAME_WET && !off && sh::options::Fps() > 30;
    }

    void SetResolveReadback(bool on)
    {
#if SH_HAVE_D3D12
        static const bool forced = std::getenv("SH_READBACK_RESOLVE") != nullptr;
        if (!forced)
            xe::gpu::d3d12::sh_readback_resolve = on ? 1 : 0;
#endif
    }

    uint32_t EarlyVblanks() { return xe::gpu::sh_early_vblanks.load(std::memory_order_relaxed); }

    void SetPresentInterval(uint32_t n)
    {
        if (xe::ui::sh_present_interval.exchange(n) == n)
            return;
        char text[128];
        if (n)
            std::snprintf(text, sizeof(text), "Frame pacing: each frame shown for exactly %u refreshes of the display", n);
        else
            std::snprintf(text, sizeof(text), "Frame pacing: frames presented as soon as they are ready");
        sh::renderer_host::Log(text);
    }

    bool PacingBins(int what, uint32_t bins[64])
    {
        auto& src = what ? xe::gpu::sh_flip_interval_ms : xe::gpu::sh_swap_interval_ms;
        for (int i = 0; i < 64; i++)
            bins[i] = src[i].load(std::memory_order_relaxed);
        return true;
    }

    bool VideoMemory(uint64_t& usedMB, uint64_t& budgetMB)
    {
#ifdef _WIN32
        static IDXGIAdapter3* adapter = [] {
            IDXGIAdapter3* a3 = nullptr;
            if (IDXGIAdapter1* a = gpu_info::HighPerformanceAdapter())
            {
                a->QueryInterface(IID_PPV_ARGS(&a3));
                a->Release();
            }
            return a3;
        }();
        DXGI_QUERY_VIDEO_MEMORY_INFO memory;
        if (adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory)))
        {
            usedMB = memory.CurrentUsage >> 20;
            budgetMB = memory.Budget >> 20;
            return true;
        }
#endif
        return false;
    }

    bool GpuTimes(uint64_t us[8], uint64_t& frames)
    {
        frames = xe::gpu::sh_gpu_frames.load(std::memory_order_relaxed);
        for (int i = 0; i < 8; i++)
            us[i] = xe::gpu::sh_gpu_time_us[i].load(std::memory_order_relaxed);
        return frames != 0;
    }

    void SetResolutionScale(uint32_t scale) { s_resolutionScale = std::clamp<uint32_t>(scale, 1, 3); }

    static std::atomic<uint64_t> s_gameplayViewNs{ 0 };
    void NoteGameplayView() { s_gameplayViewNs.store(sh::os::MonotonicNs(), std::memory_order_relaxed); }

    float DisplayAspect()
    {
        constexpr float k169 = 16.0f / 9.0f;
        uint32_t w = 1280, h = 720;
#if GAME_CONAN || GAME_DS || GAME_FR
        // Only gameplay (frames where the game's 3D camera was set up) fills the
        // wider screen; menus and movies stay 16:9.
        bool gameplay = sh::os::MonotonicNs() - s_gameplayViewNs.load(std::memory_order_relaxed) < 300000000ull;
        {
            // Diagnostics (sprint warp): when the wider view turns on and off.
            static std::atomic<int> s_last{ -1 }, s_changes{ 0 };
            if (s_last.exchange(gameplay) != int(gameplay) && s_changes.fetch_add(1) < 60)
                sh::renderer_host::Log(gameplay ? "Widescreen: gameplay view on" : "Widescreen: gameplay view off");
        }
#else
        constexpr bool gameplay = true;
#endif
#if GAME_SH
        // Splatterhouse: the shape of the frame the game drew (its 1024x576 is
        // 16:9; wider when it takes up the wider video mode of the widescreen
        // option) - never a 16:9 frame stretched.
        (void)gameplay;
        {
            uint32_t fw, fh;
            if (sh::FrontBufferSize(fw, fh) && fw * 9 > fh * 16)
            {
                w = fw;
                h = fh;
            }
        }
#elif XE_PLATFORM_WIN32
        if (gameplay && sh::options::Widescreen() && s_window && s_window->window)
        {
            uint32_t ww = s_window->window->GetActualPhysicalWidth(), wh = s_window->window->GetActualPhysicalHeight();
            if (ww && wh && float(ww) / float(wh) > k169 + 0.01f)
            {
                w = ww;
                h = wh;
                if (float(w) / float(h) > 4.0f)
                    w = h * 4;   // wider than 36:9 isn't worth it
            }
        }
#endif
        xe::gpu::sh_display_aspect_x.store(w, std::memory_order_relaxed);
        xe::gpu::sh_display_aspect_y.store(h, std::memory_order_relaxed);
        // The HUD (drawn after the final composite) stays 16:9 in the middle.
        // (Splatterhouse lays its Scaleform HUD out for the wider video mode itself.)
        xe::gpu::sh_hud_squeeze.store(!GAME_SH && sh::options::WidescreenHud() ? (16.0f / 9.0f) * float(h) / float(w) : 1.0f,
                                       std::memory_order_relaxed);
        xe::gpu::sh_hide_borders.store(sh::options::HideBorders(), std::memory_order_relaxed);
        return float(w) / float(h);
    }

    void ToggleFullscreen()
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_window->window)
            s_window->app->CallInUIThreadDeferred([] {
                bool on = !s_window->window->IsFullscreen();
                s_window->window->SetFullscreen(on);
                options::SetFullscreen(on);
            });
#endif
    }

    void SetCursorHidden(bool hidden)
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_window->window)
            s_window->app->CallInUIThread([hidden] {
                s_window->window->SetCursorVisibility(hidden ? xe::ui::Window::CursorVisibility::kHidden
                                                             : xe::ui::Window::CursorVisibility::kVisible);
            });
#endif
    }

    void RequestPassProbe()
    {
        static std::atomic<bool> s_probing{ false };
        if (!s_graphics || s_probing.exchange(true))
            return;
        sh::renderer_host::Log("Renderer: Shift+F9 - pass probe (skipping each shader in turn)");
        os::StartThread([](void*) {
            PassProbeThread(nullptr);
            s_probing = false;
        }, nullptr, 1 << 20);
    }

    void RequestBurstCapture()
    {
        if (!s_graphics || s_burstRunning.exchange(true))
            return;
        sh::renderer_host::Log("Renderer: F8 - capturing frames (SH_BURST_FRAMES, default 48)");
        sh::renderer_host::StartThread(BurstThread, nullptr, "Burst capture");
    }

    void RefreshOverlay()
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_imgui)
            s_window->app->CallInUIThread([] { UpdateOverlay(); });
#endif
    }

    // F12 / photo mode: the next presented frame as a PNG in screenshots\.
    std::atomic<bool> s_screenshotRunning{ false };

    void ScreenshotThread(void*)
    {
        auto* cp = s_graphics ? s_graphics->command_processor() : nullptr;
        xe::ui::Presenter* presenter = s_graphics ? s_graphics->presenter() : nullptr;
        xe::ui::RawImage img;
        bool ok = false;
        if (cp && presenter)
        {
            // A frame presented after the key press (the overlay isn't in it).
            uint32_t swap = cp->sh_swap_count();
            auto start = std::chrono::steady_clock::now();
            while (cp->sh_swap_count() == swap && std::chrono::steady_clock::now() - start < std::chrono::seconds(1))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ok = presenter->CaptureGuestOutput(img) && img.width;
        }
        if (ok)
        {
            std::error_code ec;
            std::filesystem::create_directories("screenshots", ec);
            std::time_t t = std::time(nullptr);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            char name[96];
            std::strftime(name, sizeof(name), "screenshots/SH_%Y-%m-%d_%H-%M-%S", &tm);
            std::string path = name;
            for (int n = 2; std::filesystem::exists(path + ".png", ec); n++)
                path = std::string(name) + "_" + std::to_string(n);
            path += ".png";
            std::vector<uint8_t> rgb(size_t(img.width) * img.height * 3);
            for (uint32_t y = 0; y < img.height; y++)
                for (uint32_t x = 0; x < img.width; x++)
                    std::memcpy(&rgb[(size_t(y) * img.width + x) * 3], img.data.data() + y * img.stride + x * 4, 3);
            ok = stbi_write_png(path.c_str(), int(img.width), int(img.height), 3, rgb.data(), int(img.width) * 3) != 0;
            std::string shown = path;
            std::replace(shown.begin(), shown.end(), '/', '\\');
            sh::renderer_host::Log(((ok ? "Screenshot saved: " : "Screenshot failed: ") + shown).c_str());
            sh::photo::SetToast(ok ? "Screenshot saved: " + shown + " (" + std::to_string(img.width) + "x" +
                                          std::to_string(img.height) + ")"
                                    : "Couldn't save the screenshot");
        }
        else
            sh::photo::SetToast("Couldn't capture the screenshot");
        s_screenshotRunning = false;
    }

    void SaveScreenshot()
    {
        if (!s_graphics || s_screenshotRunning.exchange(true))
            return;
        sh::renderer_host::StartThread(ScreenshotThread, nullptr, "Screenshot");
    }

    void SetQuitHold(float progress)
    {
#if XE_PLATFORM_WIN32
        float was = s_quitHold.exchange(progress);
        if (was < 0 && progress >= 0 && s_window && s_window->app && s_imgui)
            s_window->app->CallInUIThread([] { UpdateOverlay(); });
#else
        (void)progress;
#endif
    }

    void AchievementUnlocked()
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_imgui)
            s_window->app->CallInUIThread([] { UpdateOverlay(); });
#endif
    }

    void ToggleOverlay()
    {
#if XE_PLATFORM_WIN32
        if (s_window && s_window->app && s_imgui)
        {
            s_overlayOpen = !s_overlayOpen;
            s_window->app->CallInUIThread([] { UpdateOverlay(); });
        }
#endif
    }

    bool OverlayOpen()
    {
#if XE_PLATFORM_WIN32
        return s_overlayOpen;
#else
        return false;
#endif
    }

    void RequestDrawTrace(int frames)
    {
        xe::gpu::sh_draw_trace_frames = frames;
    }

    void RecheckTextures()
    {
        xe::gpu::sh_texture_recheck = true;
    }

    void RequestTextureDump()
    {
        xe::gpu::sh_texture_dump_frames = 2;
    }

    uint32_t ReadRegister(uint32_t index)
    {
        if (!s_graphics || index >= xe::gpu::RegisterFile::kRegisterCount)
            return 0;
        return s_graphics->register_file()->values[index];
    }
}
