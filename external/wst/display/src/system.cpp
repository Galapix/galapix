// SPDX-FileCopyrightText: 2018 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <SDL3/SDL.h>

#include <iostream>
#include <sstream>

#include <logmich/log.hpp>

#include <wstdisplay/opengl_window.hpp>

#include <wstsystem/system.hpp>

namespace wstsystem {

System::System() :
  sig_keyboard_event(),
  sig_text_input_event(),
  sig_text_editing_event(),
  sig_mouse_button_event(),
  sig_mouse_motion_event(),
  sig_mouse_wheel_event(),
  m_quit(false),
  m_windows(),
  m_sig_event()
{
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::ostringstream os;
    os << "Couldn't initialize SDL: " << SDL_GetError();
    throw std::runtime_error(os.str());
  }
  atexit(SDL_Quit);
}

System::~System()
{
  SDL_Quit();
}

std::unique_ptr<wstdisplay::OpenGLWindow>
System::create_window(wstdisplay::OpenGLWindow::Params const& params)
{
  auto window = std::make_unique<wstdisplay::OpenGLWindow>(*this, params);

  m_windows[window->get_id()] = window.get();
  return window;
}

std::unique_ptr<wstdisplay::OpenGLWindow>
System::create_window(std::string title, geom::isize const& size)
{
  return create_window({
      .title = std::move(title),
      .icon = {},
      .size = size,
      .resizable = true
   });
}

void
System::run()
{
  m_quit = false;
  while (!m_quit)
  {
    update();
  }
}

void
System::update()
{
  SDL_Event event;
  while (SDL_PollEvent(&event))
  {
    m_sig_event(event);

    // https://wiki.libsdl.org/SDL_EventType
    switch(event.type)
    {
      case SDL_EVENT_QUIT:
        // FIXME: This should be a bit more gentle, but will do for now
        m_quit = true;
        break;

      case SDL_EVENT_WINDOW_RESIZED:
        {
          auto it = m_windows.find(event.window.windowID);
          if (it != m_windows.end()) {
            it->second->handle_event(event.window);
          }
        }
        break;


      case SDL_EVENT_KEY_UP:
      case SDL_EVENT_KEY_DOWN:
        sig_keyboard_event(event.key);
        break;

      case SDL_EVENT_TEXT_EDITING:
        sig_text_editing_event(event.edit);
        break;

      case SDL_EVENT_TEXT_INPUT:
        sig_text_input_event(event.text);
        break;

      case SDL_EVENT_KEYMAP_CHANGED:
        break;

      case SDL_EVENT_MOUSE_MOTION:
        sig_mouse_motion_event(event.motion);
        break;

      case SDL_EVENT_MOUSE_BUTTON_UP:
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
        sig_mouse_button_event(event.button);
        break;

      case SDL_EVENT_JOYSTICK_ADDED:
      case SDL_EVENT_JOYSTICK_REMOVED:
      case SDL_EVENT_JOYSTICK_AXIS_MOTION:
      case SDL_EVENT_JOYSTICK_BALL_MOTION:
      case SDL_EVENT_JOYSTICK_HAT_MOTION:
      case SDL_EVENT_JOYSTICK_BUTTON_UP:
      case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
        break;

      case SDL_EVENT_GAMEPAD_REMOVED:
      case SDL_EVENT_GAMEPAD_REMAPPED:
      case SDL_EVENT_GAMEPAD_AXIS_MOTION:
      case SDL_EVENT_GAMEPAD_BUTTON_UP:
      case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
      case SDL_EVENT_GAMEPAD_ADDED:
        break;

      case SDL_EVENT_CLIPBOARD_UPDATE:
        break;

      case SDL_EVENT_DROP_FILE:
      case SDL_EVENT_DROP_TEXT:
      case SDL_EVENT_DROP_BEGIN:
      case SDL_EVENT_DROP_COMPLETE:
        break;

      case SDL_EVENT_AUDIO_DEVICE_ADDED:
      case SDL_EVENT_AUDIO_DEVICE_REMOVED:
        break;

      case SDL_EVENT_RENDER_TARGETS_RESET:
      case SDL_EVENT_RENDER_DEVICE_RESET:
        break;

      case SDL_EVENT_USER:
        break;

      default:
        log_debug("System: unhandled event: {}", event.type);
        break;
    }
  }
}

int
System::get_ticks()
{
  return SDL_GetTicks();
}

void
System::delay(int msec)
{
  SDL_Delay(msec);
}

void
System::remove_window(uint32_t id)
{
  m_windows.erase(id);
}

void
System::quit()
{
  m_quit = true;
}

} // namespace wstsystem

/* EOF */
