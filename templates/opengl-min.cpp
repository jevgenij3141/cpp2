#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_opengl.h>

#include <iostream>
#include <memory>

int main() {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << SDL_GetError() << '\n';
        return 1;
    }
    struct Quit { ~Quit() { SDL_Quit(); } } quit;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("OpenGL Starter", 800, 480, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE),
        SDL_DestroyWindow);
    auto *context = window ? SDL_GL_CreateContext(window.get()) : nullptr;
    if (!context) {
        std::cerr << SDL_GetError() << '\n';
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT ||
                (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE)) running = false;
        }
        int width = 0, height = 0;
        SDL_GetWindowSizeInPixels(window.get(), &width, &height);
        glViewport(0, 0, width, height);
        glClearColor(0.08f, 0.16f, 0.3f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        SDL_GL_SwapWindow(window.get());
        SDL_Delay(1);
    }
    SDL_GL_DestroyContext(context);
}
