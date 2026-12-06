#pragma once

#include <SDL3/SDL.h>

struct alignas(16) Frame {
    float width = 1, height = 1, time = 0, angle = 0;
    float lateral = 0, distance = 0, gateX = 0, gateDistance = 24;
};

class Renderer {
public:
    explicit Renderer(const char *title);
    ~Renderer();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    void draw(Frame frame);
    SDL_Window *window() const;

private:
    struct State;
    State *state_;
};
