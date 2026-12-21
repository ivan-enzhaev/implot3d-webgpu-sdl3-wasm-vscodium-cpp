#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_wgpu.h>
#include <webgpu/webgpu.h>

#include <array>
#include <cmath>
#include <cstdint>

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_wgpu.h>
#include <implot3d.h>

struct AppState
{
    SDL_Window *window = nullptr;
    WGPUInstance instance = nullptr;
    WGPUSurface surface = nullptr;
    WGPUAdapter adapter = nullptr;
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    WGPUTextureFormat surface_format = WGPUTextureFormat_Undefined;

    uint32_t width = 0;
    uint32_t height = 0;
    bool surface_configured = false;
    bool ready = false;
    bool failed = false;

    bool imgui_initialized = false;
    bool implot3d_initialized = false;
    bool sdl3_backend_initialized = false;
    bool wgpu_backend_initialized = false;

    Uint64 last_ticks = 0;
    float phase = 0.0f;
};

static void configure_surface(AppState *state, uint32_t width, uint32_t height)
{
    if (!state || !state->device || !state->surface ||
        state->surface_format == WGPUTextureFormat_Undefined ||
        width == 0 || height == 0)
    {
        return;
    }

    WGPUSurfaceConfiguration config {};
    config.device = state->device;
    config.format = state->surface_format;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = width;
    config.height = height;
    config.presentMode = WGPUPresentMode_Fifo;
    config.alphaMode = WGPUCompositeAlphaMode_Auto;

    wgpuSurfaceConfigure(state->surface, &config);
    state->width = width;
    state->height = height;
    state->surface_configured = true;
}

static bool init_imgui_and_implot3d(AppState *state)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    state->imgui_initialized = true;

    ImPlot3D::CreateContext();
    state->implot3d_initialized = true;

    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr; // Do not attempt to write imgui.ini inside the browser

    ImGui::StyleColorsDark();

    if (!ImGui_ImplSDL3_InitForOther(state->window))
    {
        SDL_Log("Failed to initialize ImGui SDL3 backend");
        return false;
    }
    state->sdl3_backend_initialized = true;

    ImGui_ImplWGPU_InitInfo init_info {};
    init_info.Device = state->device;
    init_info.NumFramesInFlight = 3;
    init_info.RenderTargetFormat = state->surface_format;
    init_info.DepthStencilFormat = WGPUTextureFormat_Undefined;

    if (!ImGui_ImplWGPU_Init(&init_info))
    {
        SDL_Log("Failed to initialize ImGui WebGPU backend");
        return false;
    }
    state->wgpu_backend_initialized = true;

    return true;
}

static void on_uncaptured_error(WGPUDevice const * /*device*/,
                                WGPUErrorType type,
                                WGPUStringView message,
                                void * /*userdata1*/,
                                void * /*userdata2*/)
{
    SDL_Log("WebGPU uncaptured error (%d): %.*s",
            static_cast<int>(type),
            static_cast<int>(message.length),
            message.data ? message.data : "");
}

static void on_device_lost(WGPUDevice const * /*device*/,
                           WGPUDeviceLostReason reason,
                           WGPUStringView message,
                           void * /*userdata1*/,
                           void * /*userdata2*/)
{
    SDL_Log("WebGPU device lost (%d): %.*s",
            static_cast<int>(reason),
            static_cast<int>(message.length),
            message.data ? message.data : "");
}

static void on_device_request_ended(WGPURequestDeviceStatus status,
                                    WGPUDevice device,
                                    WGPUStringView message,
                                    void *userdata1,
                                    void * /*userdata2*/)
{
    auto *state = static_cast<AppState *>(userdata1);
    if (status != WGPURequestDeviceStatus_Success || !device)
    {
        SDL_Log("Failed to acquire WebGPU device (%d): %.*s",
                static_cast<int>(status),
                static_cast<int>(message.length),
                message.data ? message.data : "");
        state->failed = true;
        return;
    }

    state->device = device;
    state->queue = wgpuDeviceGetQueue(state->device);

    WGPUSurfaceCapabilities caps {};
    WGPUStatus caps_status = wgpuSurfaceGetCapabilities(state->surface, state->adapter, &caps);
    if (caps_status != WGPUStatus_Success || caps.formatCount == 0)
    {
        SDL_Log("Failed to query WebGPU surface capabilities");
        if (caps_status == WGPUStatus_Success)
        {
            wgpuSurfaceCapabilitiesFreeMembers(caps);
        }
        state->failed = true;
        return;
    }

    state->surface_format = caps.formats[0];
    wgpuSurfaceCapabilitiesFreeMembers(caps);

    int width = 0;
    int height = 0;
    if (SDL_GetWindowSizeInPixels(state->window, &width, &height) && width > 0 && height > 0)
    {
        configure_surface(state, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    }

    if (!init_imgui_and_implot3d(state))
    {
        state->failed = true;
        return;
    }

    state->last_ticks = SDL_GetTicksNS();
    state->ready = true;
}

static void on_adapter_request_ended(WGPURequestAdapterStatus status,
                                     WGPUAdapter adapter,
                                     WGPUStringView message,
                                     void *userdata1,
                                     void * /*userdata2*/)
{
    auto *state = static_cast<AppState *>(userdata1);
    if (status != WGPURequestAdapterStatus_Success || !adapter)
    {
        SDL_Log("Failed to acquire WebGPU adapter (%d): %.*s",
                static_cast<int>(status),
                static_cast<int>(message.length),
                message.data ? message.data : "");
        state->failed = true;
        return;
    }

    state->adapter = adapter;

    WGPUDeviceDescriptor device_desc {};
    device_desc.label = {"ImPlot3D Device", WGPU_STRLEN};
    device_desc.uncapturedErrorCallbackInfo.callback = on_uncaptured_error;
    device_desc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    device_desc.deviceLostCallbackInfo.callback = on_device_lost;

    WGPURequestDeviceCallbackInfo device_cb_info {};
    device_cb_info.mode = WGPUCallbackMode_AllowSpontaneous;
    device_cb_info.callback = on_device_request_ended;
    device_cb_info.userdata1 = state;

    wgpuAdapterRequestDevice(state->adapter, &device_desc, device_cb_info);
}

SDL_AppResult SDL_AppInit(void **appstate, int /*argc*/, char * /*argv*/[])
{
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        SDL_Log("SDL initialization failed: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }

    auto *state = new AppState {};
    *appstate = state;

    state->window = SDL_CreateWindow(
        "SDL3 + ImPlot3D + WebGPU",
        640,
        480,
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!state->window)
    {
        SDL_Log("Failed to create window: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }

    WGPUInstanceDescriptor instance_desc {};
    state->instance = wgpuCreateInstance(&instance_desc);
    if (!state->instance)
    {
        SDL_Log("Failed to create WebGPU instance");
        return SDL_APP_FAILURE;
    }

    if (!SDL_WGPU_CreateSurface(state->window, state->instance, &state->surface))
    {
        SDL_Log("Failed to create WebGPU surface: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }

    WGPURequestAdapterOptions adapter_opts {};
    adapter_opts.compatibleSurface = state->surface;

    WGPURequestAdapterCallbackInfo adapter_cb_info {};
    adapter_cb_info.mode = WGPUCallbackMode_AllowSpontaneous;
    adapter_cb_info.callback = on_adapter_request_ended;
    adapter_cb_info.userdata1 = state;

    wgpuInstanceRequestAdapter(state->instance, &adapter_opts, adapter_cb_info);

    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
    auto *state = static_cast<AppState *>(appstate);
    if (state && state->sdl3_backend_initialized)
    {
        ImGui_ImplSDL3_ProcessEvent(event);
    }

    if (event->type == SDL_EVENT_QUIT)
    {
        return SDL_APP_SUCCESS;
    }

    if (event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
    {
        int new_w = event->window.data1;
        int new_h = event->window.data2;
        if (state && state->ready && new_w > 0 && new_h > 0)
        {
            configure_surface(state, static_cast<uint32_t>(new_w), static_cast<uint32_t>(new_h));
        }
    }

    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
    auto *state = static_cast<AppState *>(appstate);
    if (!state)
    {
        return SDL_APP_FAILURE;
    }

    if (state->instance)
    {
        wgpuInstanceProcessEvents(state->instance);
    }

    if (state->failed)
    {
        return SDL_APP_FAILURE;
    }

    if (!state->ready || !state->surface_configured)
    {
        return SDL_APP_CONTINUE;
    }

    const Uint64 now = SDL_GetTicksNS();
    const float dt = (state->last_ticks > 0 && now > state->last_ticks)
        ? static_cast<float>(now - state->last_ticks) / 1'000'000'000.0f
        : (1.0f / 60.0f);
    state->last_ticks = now;

    // Clamp dt so switching browser tabs does not jump the animation
    const float clamped_dt = dt < 0.1f ? dt : 0.1f;
    state->phase += clamped_dt * 1.5f;

    // Update dynamic 3D helix data
    constexpr int N = 200;
    constexpr float kTwoPi = 2.0f * 3.14159265358979323846f;
    std::array<float, N> xs {};
    std::array<float, N> ys {};
    std::array<float, N> zs {};
    for (int i = 0; i < N; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(N - 1);
        const float angle = t * 3.0f * kTwoPi + state->phase;
        xs[i] = 0.5f + 0.35f * std::cos(angle);
        ys[i] = 0.5f + 0.35f * std::sin(angle);
        zs[i] = t;
    }

    ImGui_ImplWGPU_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    // Fill the canvas cleanly with the ImPlot3D panel
    const ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
    ImGui::Begin("ImPlot3D", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);

    if (ImPlot3D::BeginPlot("Dynamic 3D Helix", ImVec2(-1.0f, -1.0f)))
    {
        ImPlot3D::PlotLine("Helix", xs.data(), ys.data(), zs.data(), N);
        ImPlot3D::EndPlot();
    }

    ImGui::End();

    ImGui::Render();

    WGPUSurfaceTexture surface_texture {};
    wgpuSurfaceGetCurrentTexture(state->surface, &surface_texture);
    if (surface_texture.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
        surface_texture.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)
    {
        if (surface_texture.texture)
        {
            wgpuTextureRelease(surface_texture.texture);
        }
        if (surface_texture.status == WGPUSurfaceGetCurrentTextureStatus_Outdated ||
            surface_texture.status == WGPUSurfaceGetCurrentTextureStatus_Lost)
        {
            configure_surface(state, state->width, state->height);
        }
        return SDL_APP_CONTINUE;
    }

    if (!surface_texture.texture)
    {
        return SDL_APP_CONTINUE;
    }

    WGPUTextureView target_view = wgpuTextureCreateView(surface_texture.texture, nullptr);
    if (!target_view)
    {
        wgpuTextureRelease(surface_texture.texture);
        return SDL_APP_CONTINUE;
    }

    WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(state->device, nullptr);

    WGPURenderPassColorAttachment color_attachment {};
    color_attachment.view = target_view;
    color_attachment.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    color_attachment.loadOp = WGPULoadOp_Clear;
    color_attachment.storeOp = WGPUStoreOp_Store;
    color_attachment.clearValue = {0.12, 0.12, 0.14, 1.0};

    WGPURenderPassDescriptor pass_desc {};
    pass_desc.colorAttachmentCount = 1;
    pass_desc.colorAttachments = &color_attachment;

    WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &pass_desc);
    ImGui_ImplWGPU_RenderDrawData(ImGui::GetDrawData(), pass);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);

    WGPUCommandBuffer command = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuQueueSubmit(state->queue, 1, &command);

    wgpuCommandBufferRelease(command);
    wgpuCommandEncoderRelease(encoder);
    wgpuTextureViewRelease(target_view);
    wgpuTextureRelease(surface_texture.texture);

#ifndef __EMSCRIPTEN__
    wgpuSurfacePresent(state->surface);
#endif

    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult /*result*/)
{
    if (!appstate)
    {
        return;
    }

    auto *state = static_cast<AppState *>(appstate);
    if (state->wgpu_backend_initialized)
    {
        ImGui_ImplWGPU_Shutdown();
    }
    if (state->sdl3_backend_initialized)
    {
        ImGui_ImplSDL3_Shutdown();
    }
    if (state->implot3d_initialized)
    {
        ImPlot3D::DestroyContext();
    }
    if (state->imgui_initialized)
    {
        ImGui::DestroyContext();
    }
    if (state->queue)
    {
        wgpuQueueRelease(state->queue);
    }
    if (state->device)
    {
        wgpuDeviceRelease(state->device);
    }
    if (state->adapter)
    {
        wgpuAdapterRelease(state->adapter);
    }
    if (state->surface)
    {
        SDL_WGPU_DestroySurface(state->surface);
    }
    if (state->instance)
    {
        wgpuInstanceRelease(state->instance);
    }
    if (state->window)
    {
        SDL_DestroyWindow(state->window);
    }
    delete state;
}
