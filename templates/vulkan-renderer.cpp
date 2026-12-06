#include "graphics.h"

#include <memory>
#include <stdexcept>
#include <string>

namespace {
SDL_GPUShader *shader(SDL_GPUDevice *device, SDL_GPUShaderStage stage, const char *name) {
    const auto path = std::string(SDL_GetBasePath()) + name;
    size_t size = 0;
    std::unique_ptr<void, decltype(&SDL_free)> bytes(SDL_LoadFile(path.c_str(), &size), SDL_free);
    if (!bytes) throw std::runtime_error(path + ": " + SDL_GetError());
    SDL_GPUShaderCreateInfo config{};
    config.code = static_cast<const Uint8 *>(bytes.get());
    config.code_size = size;
    config.entrypoint = "main";
    config.format = SDL_GPU_SHADERFORMAT_SPIRV;
    config.stage = stage;
    config.num_uniform_buffers = stage == SDL_GPU_SHADERSTAGE_FRAGMENT ? 1 : 0;
    return SDL_CreateGPUShader(device, &config);
}
}

struct Renderer::State {
    SDL_Window *window = nullptr;
    SDL_GPUDevice *device = nullptr;
    SDL_GPUGraphicsPipeline *pipeline = nullptr;
    bool claimed = false;

    ~State() {
        if (device) {
            SDL_WaitForGPUIdle(device);
            if (pipeline) SDL_ReleaseGPUGraphicsPipeline(device, pipeline);
            if (claimed) SDL_ReleaseWindowFromGPUDevice(device, window);
            SDL_DestroyGPUDevice(device);
        }
        if (window) SDL_DestroyWindow(window);
    }
};

Renderer::Renderer(const char *title) {
    auto state = std::make_unique<State>();
    state->device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, "vulkan");
    if (!state->device) throw std::runtime_error(SDL_GetError());
    state->window = SDL_CreateWindow(title, 960, 540, SDL_WINDOW_RESIZABLE);
    if (!state->window || !SDL_ClaimWindowForGPUDevice(state->device, state->window))
        throw std::runtime_error(SDL_GetError());
    state->claimed = true;

    const auto releaseShader = [&](SDL_GPUShader *value) { SDL_ReleaseGPUShader(state->device, value); };
    std::unique_ptr<SDL_GPUShader, decltype(releaseShader)> vertex(
        shader(state->device, SDL_GPU_SHADERSTAGE_VERTEX, "scene.vert.spv"), releaseShader);
    if (!vertex) throw std::runtime_error(SDL_GetError());
    std::unique_ptr<SDL_GPUShader, decltype(releaseShader)> fragment(
        shader(state->device, SDL_GPU_SHADERSTAGE_FRAGMENT, "scene.frag.spv"), releaseShader);
    if (!fragment) throw std::runtime_error(SDL_GetError());
    SDL_GPUColorTargetDescription target{};
    target.format = SDL_GetGPUSwapchainTextureFormat(state->device, state->window);
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vertex.get();
    info.fragment_shader = fragment.get();
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    state->pipeline = SDL_CreateGPUGraphicsPipeline(state->device, &info);
    if (!state->pipeline) throw std::runtime_error(SDL_GetError());
    fragment.reset();
    vertex.reset();
    state_ = state.release();
}

Renderer::~Renderer() { delete state_; }
SDL_Window *Renderer::window() const { return state_->window; }

void Renderer::draw(Frame frame) {
    auto *command = SDL_AcquireGPUCommandBuffer(state_->device);
    if (!command) throw std::runtime_error(SDL_GetError());
    SDL_GPUTexture *swapchain = nullptr;
    Uint32 width = 0, height = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(command, state_->window, &swapchain, &width, &height)) {
        const std::string error = SDL_GetError();
        SDL_CancelGPUCommandBuffer(command);
        throw std::runtime_error(error);
    }
    if (swapchain) {
        frame.width = float(width);
        frame.height = float(height);
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_PushGPUFragmentUniformData(command, 0, &frame, sizeof(frame));
        auto *pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, state_->pipeline);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }
    if (!SDL_SubmitGPUCommandBuffer(command)) throw std::runtime_error(SDL_GetError());
}
