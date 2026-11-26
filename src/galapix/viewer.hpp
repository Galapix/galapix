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

#ifndef HEADER_GALAPIX_GALAPIX_VIEWER_HPP
#define HEADER_GALAPIX_GALAPIX_VIEWER_HPP

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <surf/color.hpp>
#include <wstdisplay/fwd.hpp>

#include "galapix/touch_gesture.hpp"
#include "galapix/viewer_state.hpp"
#include "job/job_manager.hpp"
#include "math/vector2f.hpp"
#include "math/vector2i.hpp"
#include "tools/tools.hpp"

namespace thumtoo { class Client; class RemoteCache; struct RemoteInfo; }

namespace galapix {

class System;
class Workspace;

enum class MouseButton
{
  LEFT=1, MIDDLE=2, RIGHT=3
};

enum class Key
{
  NO_KEY, ZOOM_IN, ZOOM_OUT, ROTATE
};

class Viewer
{
private:
  static Viewer* current_;

public:
  static Viewer* current() { return current_; }

public:
  Viewer(System& system, Workspace* workspace);
  ~Viewer();

  /** Record the frame into \a canvas and render it with \a renderer,
      between Renderer::begin_frame() and end_frame() */
  void draw(wstdisplay::Renderer& renderer, wstdisplay::Canvas& canvas);
  void update(float delta);

  void redraw();

  ViewerState& get_state() { return m_state; }
  Workspace*   get_workspace() { return m_workspace; }

  void on_key_up(Key key);
  void on_key_down(Key key);

  void on_mouse_motion(Vector2i const& pos, Vector2i const& rel);
  void on_mouse_button_down(Vector2i const& pos, MouseButton btn);
  void on_mouse_button_up(Vector2i const& pos, MouseButton btn);

  /** Touchscreen: one finger pans, two pinch zoom and twist rotate.
      Positions are in screen coordinates. Times come from the input events. */
  void on_finger_down(std::int64_t id, Vector2f const& pos, std::chrono::nanoseconds time);
  void on_finger_motion(std::int64_t id, Vector2f const& pos, std::chrono::nanoseconds time);
  void cancel_touch();
  void on_finger_up(std::int64_t id, std::chrono::nanoseconds time);
  bool touch_active() const { return m_touch.active(); }

  bool is_active() const;

  void set_grid(Vector2f const& offset, Sizef const& size);

  // Tool Controls
  void set_tools(ToolSet const& tools);
  void set_pan_tool() { set_tools(kPanTools); }
  void set_zoom_tool() { set_tools(kZoomRectTools); }
  void set_grid_tool() { set_tools(kGridTools); }
  void set_move_resize_tool() { set_tools(kMoveResizeTools); }
  void set_move_rotate_tool() { set_tools(kMoveRotateTools); }

  // Gamma Controls
  void increase_contrast();
  void decrease_contrast();

  void increase_brightness();
  void decrease_brightness();

  void increase_gamma();
  void decrease_gamma();

  void reset_gamma();

  // View Controls
  void zoom_to_selection();
  void zoom_home();
  void rotate_view_90();
  void rotate_view_270();
  void reset_view_rotation();
  bool rotation_locked() const { return m_rotation_locked; }
  void set_rotation_locked(bool locked);

  // Other stuff
  void toggle_grid();
  void toggle_pinned_grid();

  void toggle_background_color(bool backwards = false);

  void layout_auto();
  void layout_random();
  void layout_solve_overlaps();
  void layout_tight();
  void open_builtin_mandelbrot();
  void layout_spiral();
  void layout_vertical();

  void delete_selection();
  void toggle_trackball_mode();
  bool get_trackball_mode() const;

  void load();
  void save();

  /** Open files/dirs from the desktop (drag-and-drop or similar).
      Expands archives and PDFs the same way as the command line. */
  void open_paths(std::vector<std::string> const& paths);

#ifdef HAVE_THUMTOO
  std::size_t open_server_images(std::shared_ptr<thumtoo::Client> const& client,
                                 std::vector<std::string> const& uris);
#elif defined(GALAPIX_ANDROID_SERVER)
  std::size_t open_server_images(std::shared_ptr<thumtoo::RemoteCache> const& server,
                                 std::vector<thumtoo::RemoteInfo> const& rows);
#endif

  /** Apply batches produced by open_paths worker (GUI thread only). */
  void process_pending_opens();

  void refresh_selection();

  void clear_cache();
  void cleanup_cache();

  void sort_image_list();
  void sort_reverse_image_list();
  void shuffle_image_list();

  void isolate_selection();

  void print_images();
  void print_info();
  void print_state();

  void reshape(Size const& size);

  int get_width() const { return m_size.width(); }
  int get_height() const { return m_size.height(); }
  geom::isize get_size() const { return m_size; }

private:
  bool is_touch_coasting() const;

  System& m_system;
  Workspace* m_workspace;
  JobManager m_job_manager;
#ifdef HAVE_THUMTOO
  std::shared_ptr<thumtoo::Client> m_thumtoo;
#endif
  /** Expanded URLs from open_paths background thread (no FS on GUI). */
  std::mutex m_pending_open_mu;
  std::vector<std::vector<std::string> > m_pending_open_batches;
  std::atomic<bool> m_mark_for_redraw;
  bool  m_draw_grid;
  bool  m_pin_grid;
  float m_gamma;
  float m_brightness;
  float m_contrast;

  ViewerState m_state;
  geom::isize m_size;

  /** Tool state per mouse button (MouseButton - 1) */
  std::array<ToolDrag, 3> m_buttons;
  /** Tools held with keys (Home/End zoom, Shift rotates the view) */
  ToolDrag m_key_zoom_in;
  ToolDrag m_key_zoom_out;
  ToolDrag m_key_view_rotate;
  bool m_trackball_mode;
  TouchGesture m_touch;
  std::chrono::nanoseconds m_touch_sample_time{};
  /** View offset change per second, sampled during a one-finger pan. */
  glm::vec2 m_touch_pan_velocity{0.0f};
  bool m_rotation_locked = false;
  ToolDrag m_touch_drag{};
  std::optional<std::int64_t> m_touch_tool_finger{};

  Vector2i m_mouse_pos;

  int m_background_color;
  std::vector<surf::Color> m_background_colors;

  Vector2f m_grid_offset;
  Sizef    m_grid_size;
  surf::Color m_grid_color;

private:
  Viewer (Viewer const&);
  Viewer& operator= (Viewer const&);
};

} // namespace galapix

#endif

/* EOF */
