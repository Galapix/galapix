// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <chrono>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <wstdisplay/canvas.hpp>
#include <wstdisplay/opengl_window.hpp>
#include <wstdisplay/renderer.hpp>
#include <wstsystem/system.hpp>

#include "app/imgui_overlay.hpp"
#include "galapix/options.hpp"
#include "galapix/system.hpp"
#include "galapix/viewer.hpp"
#include "galapix/workspace.hpp"

namespace {

class BuiltinSystem final : public galapix::System
{
public:
  void launch_viewer(galapix::Workspace&, galapix::Options&) override {}
  bool requires_command_line_args() override { return false; }
  void trigger_redraw() override {}
  void set_trackball_mode(bool) override {}
};

void run_viewer()
{
  wstsystem::System sdl;
  auto window = sdl.create_window({
    .title = "Galapix",
#ifdef __ANDROID__
    // SDL's Android fullscreen mode hides both system bars with immersive sticky.
    .mode = wstdisplay::OpenGLWindow::Mode::FullscreenDesktop,
#endif
    .resizable = true,
    .anti_aliasing = galapix::Options::default_anti_aliasing,
    .api = wstdisplay::OpenGLWindow::Api::GLES2,
  });
  galapix::Workspace workspace;
  BuiltinSystem system;
  galapix::Viewer viewer(system, &workspace);
  viewer.open_builtin_mandelbrot();
  wstdisplay::Canvas canvas;
  galapix::ImguiOverlay overlay;
  if (!overlay.init(window->get_sdl_window(), SDL_GL_GetCurrentContext())) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Could not initialize the toolbar");
  }
  bool fitted = false;

  bool foreground = true;
  auto handle_event = [&](SDL_Event const& event) {
    overlay.process_event(event);
    switch (event.type) {
      case SDL_EVENT_QUIT:
      case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        return false;
      case SDL_EVENT_WILL_ENTER_BACKGROUND:
        foreground = false;
        overlay.cancel_touch();
        viewer.cancel_touch();
        break;
      case SDL_EVENT_DID_ENTER_FOREGROUND:
        foreground = true;
        viewer.reshape(window->get_size());
        break;
      case SDL_EVENT_WINDOW_RESIZED:
        window->handle_event(event.window);
        viewer.reshape(window->get_size());
        break;
      case SDL_EVENT_WINDOW_FOCUS_LOST:
      case SDL_EVENT_FINGER_CANCELED:
        overlay.cancel_touch();
        viewer.cancel_touch();
        break;
      case SDL_EVENT_FINGER_DOWN:
      case SDL_EVENT_FINGER_MOTION:
      case SDL_EVENT_FINGER_UP: {
        auto const& finger = event.tfinger;
        auto const size = window->get_size();
        galapix::Vector2f const pos(finger.x * static_cast<float>(size.width()),
                                    finger.y * static_cast<float>(size.height()));
        if (overlay.process_touch(event.type, finger.fingerID, pos.x(), pos.y())) {
          break;
        }
        if (event.type == SDL_EVENT_FINGER_DOWN) {
          viewer.on_finger_down(finger.fingerID, pos, std::chrono::nanoseconds(finger.timestamp));
        } else if (event.type == SDL_EVENT_FINGER_MOTION) {
          viewer.on_finger_motion(finger.fingerID, pos, std::chrono::nanoseconds(finger.timestamp));
        } else {
          viewer.on_finger_up(finger.fingerID, std::chrono::nanoseconds(finger.timestamp));
        }
        break;
      }
      default:
        break;
    }
    return true;
  };

  Uint64 ticks = SDL_GetTicks();
  for (;;) {
    SDL_Event event;
    if (!foreground && SDL_WaitEvent(&event) && !handle_event(event)) {
      break;
    }
    while (SDL_PollEvent(&event)) {
      if (!handle_event(event)) {
        workspace.clear_cache();
        return;
      }
    }
    Uint64 const now = SDL_GetTicks();
    float const delta = static_cast<float>(now - ticks) / 1000.0f;
    ticks = now;
    auto const size = window->get_drawable_size();
    if (foreground && size.width() > 0 && size.height() > 0) {
      if (!fitted) {
        auto const logical_size = window->get_size();
        if (logical_size.width() <= 0 || logical_size.height() <= 0) {
          continue;
        }
        viewer.reshape(logical_size);
        viewer.layout_tight();
        viewer.zoom_to_selection();
        fitted = true;
      }
      viewer.update(delta);
      auto& renderer = window->get_renderer();
      renderer.begin_frame(size);
      viewer.draw(renderer, canvas);
      renderer.end_frame();
      overlay.begin_frame();
      overlay.draw_status(viewer);
      overlay.end_frame();
      window->swap_buffers();
    }
  }
  workspace.clear_cache();
}

} // namespace

int main(int, char**)
{
  SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
  try {
    run_viewer();
    return 0;
  } catch (std::exception const& error) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", error.what());
    return 1;
  }
}
