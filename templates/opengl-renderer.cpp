#include "graphics.h"

#include <GL/glew.h>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>

namespace {
GLuint shader(GLenum stage, const char *name) {
    const auto path = std::string(SDL_GetBasePath()) + name;
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Cannot read shader: " + path);
    std::string source = "#version 330 core\n";
#ifdef RIDGE_RUN
    source += "#define RIDGE_RUN 1\n";
#endif
    source.append(std::istreambuf_iterator<char>(input), {});
    const char *code = source.c_str();
    const auto id = glCreateShader(stage);
    glShaderSource(id, 1, &code, nullptr);
    glCompileShader(id);
    GLint ok = GL_FALSE;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (ok) return id;
    char log[4096]{};
    glGetShaderInfoLog(id, sizeof(log), nullptr, log);
    glDeleteShader(id);
    throw std::runtime_error(path + ": " + log);
}
}

struct Renderer::State {
    SDL_Window *window = nullptr;
    SDL_GLContext context = nullptr;
    GLuint program = 0, vao = 0;
    GLint camera = -1, motion = -1;

    ~State() {
        if (vao) glDeleteVertexArrays(1, &vao);
        if (program) glDeleteProgram(program);
        if (context) SDL_GL_DestroyContext(context);
        if (window) SDL_DestroyWindow(window);
    }
};

Renderer::Renderer(const char *title) {
    auto state = std::make_unique<State>();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    state->window = SDL_CreateWindow(title, 960, 540, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (state->window) state->context = SDL_GL_CreateContext(state->window);
    if (!state->context) throw std::runtime_error(SDL_GetError());
    glewExperimental = GL_TRUE;
    if (glewInit() != GLEW_OK) throw std::runtime_error("GLEW could not load OpenGL 3.3");
    SDL_GL_SetSwapInterval(1);
    const auto vertex = shader(GL_VERTEX_SHADER, "scene.vert");
    state->program = glCreateProgram();
    glAttachShader(state->program, vertex);
    glDeleteShader(vertex);
    const auto fragment = shader(GL_FRAGMENT_SHADER, "scene.frag");
    glAttachShader(state->program, fragment);
    glDeleteShader(fragment);
    glLinkProgram(state->program);
    GLint ok = GL_FALSE;
    glGetProgramiv(state->program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096]{};
        glGetProgramInfoLog(state->program, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    state->camera = glGetUniformLocation(state->program, "camera");
    state->motion = glGetUniformLocation(state->program, "motion");
    glGenVertexArrays(1, &state->vao);
    state_ = state.release();
}

Renderer::~Renderer() { delete state_; }
SDL_Window *Renderer::window() const { return state_->window; }

void Renderer::draw(Frame frame) {
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(state_->window, &width, &height);
    if (width <= 0 || height <= 0) return;
    glViewport(0, 0, width, height);
    glUseProgram(state_->program);
    glUniform4f(state_->camera, float(width), float(height), frame.time, frame.angle);
    glUniform4f(state_->motion, frame.lateral, frame.distance, frame.gateX, frame.gateDistance);
    glBindVertexArray(state_->vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    SDL_GL_SwapWindow(state_->window);
}
