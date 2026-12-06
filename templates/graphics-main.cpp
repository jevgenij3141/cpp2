#include "graphics.h"

#include <SDL3/SDL_main.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
#ifdef RIDGE_RUN
class Race {
public:
    void reset() { *this = Race{}; }
    void update(float dt, const bool *keys) {
        if (finished() || expired()) return;
        seconds_ += dt;
        const float steering = float(keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_D]) -
                               float(keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_A]);
        const bool accelerating = keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_W];
        const bool braking = keys[SDL_SCANCODE_DOWN] || keys[SDL_SCANCODE_S];
        const float target = braking ? 3.0f : accelerating ? 29.0f : 15.0f;
        speed_ += (target - speed_) * std::min(dt * 2.4f, 1.0f);
        x_ = std::clamp(x_ + steering * dt * (4.0f + speed_ * 0.11f), -7.5f, 7.5f);
        distance_ += speed_ * dt * (std::abs(x_) > 5.0f ? 0.48f : 1.0f);
        if (gate_ < lanes_.size() && distance_ >= gateDistance()) {
            if (std::abs(x_ - lanes_[gate_]) < 1.85f) ++score_;
            ++gate_;
        }
    }
    void write(Frame &frame) const {
        frame.lateral = x_;
        frame.distance = distance_;
        frame.gateDistance = finished() ? -20.0f : gateDistance();
        frame.gateX = finished() ? 0.0f : lanes_[gate_];
    }
    std::string title() const {
        const auto score = std::to_string(score_) + "/" + std::to_string(lanes_.size());
        if (finished() || expired()) return "Ridge Run | " + std::string(score_ >= 6 ? "Qualified" : "Try again") +
            " | Gates " + score + " | R restart";
        return "Ridge Run | Gates " + score + " | " +
            std::to_string(std::max(0, int(33.0f - seconds_))) + " s | WASD / arrows, R restart";
    }

private:
    bool finished() const { return gate_ >= lanes_.size(); }
    bool expired() const { return seconds_ >= 33.0f; }
    float gateDistance() const { return 24.0f + 37.0f * float(gate_); }
    static constexpr std::array lanes_{0.0f, -2.8f, 2.9f, 0.0f, 2.8f, -2.5f, 0.0f, 2.4f};
    size_t gate_ = 0;
    int score_ = 0;
    float seconds_ = 0, speed_ = 9, x_ = 0, distance_ = 0;
};
#endif
}

int main() try {
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    struct Quit { ~Quit() { SDL_Quit(); } } quit;
#ifdef RIDGE_RUN
    Renderer renderer("Ridge Run");
    Race race;
#else
    Renderer renderer("Interactive Triangle | Left / Right rotate, Escape exit");
#endif
    Frame frame;
    auto last = SDL_GetTicksNS();
#ifdef RIDGE_RUN
    float nextTitle = 0;
#endif
    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) running = false;
            if (event.type != SDL_EVENT_KEY_DOWN) continue;
            if (event.key.key == SDLK_ESCAPE) running = false;
#ifdef RIDGE_RUN
            if (event.key.key == SDLK_R && !event.key.repeat) {
                race.reset();
                nextTitle = frame.time;
            }
#endif
        }
        if (!running) break;
        const auto now = SDL_GetTicksNS();
        const float dt = std::min(float(now - last) * 1e-9f, 0.05f);
        last = now;
        frame.time += dt;
        const auto *keys = SDL_GetKeyboardState(nullptr);
#ifdef RIDGE_RUN
        race.update(dt, keys);
        race.write(frame);
        if (frame.time >= nextTitle) {
            SDL_SetWindowTitle(renderer.window(), race.title().c_str());
            nextTitle = frame.time + 0.15f;
        }
#else
        frame.angle += dt * (0.75f + 2.3f * (float(keys[SDL_SCANCODE_RIGHT]) - float(keys[SDL_SCANCODE_LEFT])));
#endif
        renderer.draw(frame);
        SDL_Delay(1);
    }
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
