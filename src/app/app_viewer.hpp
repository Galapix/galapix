// Galapix - an image viewer for large image collections
// Copyright (C) 2008-2019 Ingo Ruhnke <grumbel@gmail.com>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>.

#ifndef HEADER_GALAPIX_APP_VIEWER_HPP
#define HEADER_GALAPIX_APP_VIEWER_HPP

#include <SDL3/SDL.h>
#include <memory>

#include "app/imgui_overlay.hpp"
#include "app/key_bindings.hpp"

#include <wstdisplay/canvas.hpp>
#include <wstdisplay/opengl_window.hpp>
#include <wstsystem/fwd.hpp>

#include "math/size.hpp"

namespace galapix {

class Viewer;
class FileEntry;
class Image;
class Workspace;

class AppViewer
{
public:
  AppViewer(Size const& geometry, bool fullscreen, int  anti_aliasing,
            Viewer& viewer);
  ~AppViewer();

  void run();

private:
  void process_event(SDL_Event const& event);
  void process_finger_event(Uint32 type, SDL_TouchFingerEvent const& finger);
  void draw_frame();

  /** The keyboard shortcuts, also listed in the Help panel */
  KeyBindings make_key_bindings();
  void save_screenshot();
  void toggle_fullscreen();
  void toggle_tile_debug();
  void toggle_tile_requests();
  void update_gamecontrollers(float delta);

  void add_gamecontroller(SDL_JoystickID joy_id);
  void remove_gamecontroller(SDL_JoystickID joy_id);

  float get_axis(SDL_Gamepad* gamecontroller, SDL_GamepadAxis axis) const;

private:
  std::unique_ptr<wstsystem::System> m_system;
  std::unique_ptr<wstdisplay::OpenGLWindow> m_window;
  wstdisplay::Canvas m_canvas;
  Viewer& m_viewer;

  bool m_quit;
  bool m_fullscreen;
  bool m_spnav_allow_rotate;

  ImguiOverlay m_imgui;
  KeyBindings m_key_bindings;

  std::vector<SDL_Gamepad*> m_gamecontrollers;

private:
  AppViewer (AppViewer const&);
  AppViewer& operator= (AppViewer const&);
};

} // namespace galapix

#endif

/* EOF */
