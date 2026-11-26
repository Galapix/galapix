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

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <mutex>
#include <logmich/log.hpp>

#include <glm/gtx/io.hpp>
#include <glm/glm.hpp>
#include <glm/ext.hpp>

#include <surf/software_surface.hpp>
#include <surf/color.hpp>
#include <wstdisplay/canvas.hpp>
#include <wstdisplay/renderer.hpp>

#include "galapix/system.hpp"
#include "galapix/viewer.hpp"

#ifdef HAVE_THUMTOO
#  include "thumtoo/thumtoo_callback_queue.hpp"
#  include "thumtoo/thumtoo_tile_provider.hpp"
#  include "thumtoo/thumtoo_uri.hpp"
#  include <thumtoo/archive.hpp>
#  include <thumtoo/client.hpp>
#  include <thumtoo/image.hpp>
#  include <thumtoo/pdf.hpp>
#  include <thumtoo/djvu.hpp>
#  include <thumtoo/expand.hpp>
#  include <filesystem>
#endif
#include "galapix/image_opener.hpp"
#include "galapix/size_probe_session.hpp"
#include "util/url.hpp"
#include "galapix/image_tiles.hpp"
#include "galapix/mandelbrot_tile_provider.hpp"
#include "galapix/tile_lod.hpp"
#include "galapix/workspace.hpp"
#include "math/rect.hpp"
#include "math/vector2f.hpp"
#include "tools/tools.hpp"
#include "util/canvas_grid.hpp"
#include "util/filesystem.hpp"

namespace galapix {

namespace {

constexpr auto kTouchPanSampleTimeout = std::chrono::milliseconds(80);
constexpr float kTouchPanDeceleration = 5.0f;
constexpr float kTouchPanMinSpeed = 15.0f;
constexpr float kTouchPanMaxSpeed = 4000.0f;

} // namespace

using namespace surf;

Viewer* Viewer::current_ = nullptr;

Viewer::Viewer(System& system, Workspace* workspace_) :
  m_system(system),
  m_workspace(workspace_),
  m_job_manager(/*threads=*/2),
#ifdef HAVE_THUMTOO
  m_thumtoo(),
#endif
  m_pending_open_mu(),
  m_pending_open_batches(),
  m_mark_for_redraw(false),
  m_draw_grid(false),
  m_pin_grid(false),
  m_gamma(1.0f),
  m_brightness(0.0f),
  m_contrast(1.0f),
  m_state(*this),
  m_size(),
  m_buttons(),
  m_key_zoom_in{ToolKind::ZoomIn},
  m_key_zoom_out{ToolKind::ZoomOut},
  m_key_view_rotate{ToolKind::ViewRotate},
  m_trackball_mode(false),
  m_touch(),
  m_mouse_pos(),
  m_background_color(),
  m_background_colors(),
  m_grid_offset(0.0f, 0.0f),
  m_grid_size(400.0f, 300.0f),
  m_grid_color(255, 0, 0, 255)
{
  m_job_manager.start_thread();
  current_ = this;

  set_tools(kPanTools);

  m_background_color = 0;
  // Black to White
  m_background_colors.push_back(surf::Color::from_rgb888(  0,   0,   0));
  m_background_colors.push_back(surf::Color::from_rgb888( 64,  64,  64));
  m_background_colors.push_back(surf::Color::from_rgb888(128, 128, 128));
  m_background_colors.push_back(surf::Color::from_rgb888(255, 255, 255));
  // Rainbow
  m_background_colors.push_back(surf::Color::from_rgb888(255,   0,   0));
  m_background_colors.push_back(surf::Color::from_rgb888(255, 255,   0));
  m_background_colors.push_back(surf::Color::from_rgb888(255,   0, 255));
  m_background_colors.push_back(surf::Color::from_rgb888(  0, 255,   0));
  m_background_colors.push_back(surf::Color::from_rgb888(  0, 255, 255));
  m_background_colors.push_back(surf::Color::from_rgb888(  0,   0, 255));
  // Dimmed Rainbow
  m_background_colors.push_back(surf::Color::from_rgb888(128,   0,   0));
  m_background_colors.push_back(surf::Color::from_rgb888(128, 128,   0));
  m_background_colors.push_back(surf::Color::from_rgb888(128,   0, 128));
  m_background_colors.push_back(surf::Color::from_rgb888(  0, 128,   0));
  m_background_colors.push_back(surf::Color::from_rgb888(  0, 128, 128));
  m_background_colors.push_back(surf::Color::from_rgb888(  0,   0, 128));
}

Viewer::~Viewer()
{
  // Same sequence as ViewerCommand: signal quit, then join. Thread::~Thread
  // asserts m_state == kJoined — stop_thread alone left workers running.
  try {
    m_job_manager.abort_thread();
    m_job_manager.join_thread();
  } catch (...) {
  }
  if (current_ == this) {
    current_ = nullptr;
  }
}

void
Viewer::open_builtin_mandelbrot()
{
  m_workspace->add_image(URL::from_string("builtin://mandelbrot"),
                         std::make_shared<MandelbrotTileProvider>(m_job_manager));
}

void
Viewer::redraw()
{
  // Workers may call redraw(); coalesce with atomic CAS.
  bool expected = false;
  if (m_mark_for_redraw.compare_exchange_strong(expected, true))
  {
    m_system.trigger_redraw();
  }
}

void
Viewer::draw(wstdisplay::Renderer& renderer, wstdisplay::Canvas& canvas)
{
  using clock = std::chrono::steady_clock;
  static bool const frame_timing =
    std::getenv("GALAPIX_FRAME_TIMING") != nullptr;
  clock::time_point const t_frame0 =
    frame_timing ? clock::now() : clock::time_point{};
  double ms_pump = 0.0;
  double ms_prepare = 0.0;
  double ms_draw = 0.0;

  {
    auto const t0 = frame_timing ? clock::now() : clock::time_point{};
#ifdef HAVE_THUMTOO
    ThumtooCallbackQueue::instance().pump();
#endif
    if (frame_timing) {
      ms_pump = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
  }
  m_mark_for_redraw.store(false);

  // Tile requests: the scheduler issues and applies results; texture
  // uploads are capped per frame across all images.
  tile_lod::pump_if_due();
  ImageTiles::begin_frame(64);

  bool clip_debug = false;

  glm::mat4 modelview = glm::mat4(1);

  if (clip_debug)
  {
    modelview *= glm::translate(glm::vec3(static_cast<float>(m_size.width())/2.0f,
                                          static_cast<float>(m_size.height())/2.0f,
                                          0.0f));
    modelview *= glm::scale(glm::vec3(0.5f, 0.5f, 1.0f));
    modelview *= glm::translate(glm::vec3(-static_cast<float>(m_size.width())/2.0f,
                                          -static_cast<float>(m_size.height())/2.0f,
                                          0.0f));
  }

  Rectf cliprect = m_state.screen2world(Rect(0, 0, m_size.width(), m_size.height()));

  if (m_state.get_angle() != 0.0f)
  {
    modelview *= glm::translate(glm::vec3(static_cast<float>(m_size.width())/2.0f,
                                          static_cast<float>(m_size.height())/2.0f,
                                          0.0f));
    modelview *= glm::rotate(glm::radians(m_state.get_angle()), glm::vec3(0.0f, 0.0f, 1.0f)); // Rotates around 0.0
    modelview *= glm::translate(glm::vec3(-static_cast<float>(m_size.width())/2.0f,
                                          -static_cast<float>(m_size.height())/2.0f,
                                          0.0f));

    // FIXME: We enlarge the cliprect so much that we can rotate
    // freely, however this enlargement creates a cliprect that
    // might be quite a bit larger then what is really needed
    float  diagonal = geom::diagonal(cliprect);
    Vector2f center = geom::center(cliprect).as_vec();

    cliprect = Rectf(center.x() - diagonal,
                     center.y() - diagonal,
                     center.x() + diagonal,
                     center.y() + diagonal);
  }

  modelview *= glm::translate(glm::vec3(m_state.get_offset().x(), m_state.get_offset().y(), 0.0f));
  modelview *= glm::scale(glm::vec3(m_state.get_scale(), m_state.get_scale(), 1.0f));

  canvas.clear();

  if (clip_debug)
  {
    canvas.draw_rect(cliprect, surf::Color::from_rgb888(255, 0, 255), 1.0f / m_state.get_scale());
  }

  {
    auto const t0 = frame_timing ? clock::now() : clock::time_point{};
    m_workspace->prepare_tiles(renderer.get_device(), cliprect, m_state.get_scale());
    if (frame_timing) {
      ms_prepare = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
  }
  {
    auto const t0 = frame_timing ? clock::now() : clock::time_point{};
    m_workspace->draw(canvas, cliprect, m_state.get_scale());
    if (frame_timing) {
      ms_draw = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
  }

  for (ToolDrag const& drag : m_buttons) {
    tool_draw(*this, drag, canvas);
  }
#ifdef GALAPIX_BUILTIN_ONLY
  tool_draw(*this, m_touch_drag, canvas);
#endif

  // The grid is drawn in window coordinates, unaffected by the view
  canvas.set_space(wstdisplay::Space::Screen);
  if (m_draw_grid)
  {
    geom::fsize const area(m_size);
    if (m_pin_grid)
    {
      draw_grid(canvas,
                Vector2f(m_grid_offset.as_vec() * m_state.get_scale() + m_state.get_offset().as_vec()),
                m_grid_size * m_state.get_scale(),
                m_grid_color, area);
    }
    else
    {
      draw_grid(canvas, m_grid_offset, m_grid_size, m_grid_color, area);
    }
  }

  // Viewer works in window coordinates, the frame is in drawable
  // pixels, which differ on high-DPI displays
  glm::mat4 screen_matrix(1.0f);
  if (m_size.width() > 0 && m_size.height() > 0)
  {
    geom::isize const frame_size = renderer.get_frame_size();
    screen_matrix = glm::scale(glm::vec3(static_cast<float>(frame_size.width()) / static_cast<float>(m_size.width()),
                                         static_cast<float>(frame_size.height()) / static_cast<float>(m_size.height()),
                                         1.0f));
  }

  renderer.render(canvas, wstdisplay::RenderPass{
      .target = {},
      .clear = m_background_colors[static_cast<size_t>(m_background_color)],
      .world_matrix = screen_matrix * modelview,
      .screen_matrix = screen_matrix,
    });

  // First-paint / fill progress when GALAPIX_OPEN_TIMING is set. Pre-viewer
  // open is already timed in ViewerCommand; multi-second delays are here.
  if (std::getenv("GALAPIX_OPEN_TIMING") != nullptr && m_workspace) {
    static clock::time_point t0{};
    static int frame = 0;
    static bool inited = false;
    static bool saw_requests = false;
    static bool logged_first_ready = false;
    static bool logged_idle = false;

    if (!inited) {
      t0 = clock::now();
      inited = true;
      std::cout << "[open-timing] viewer first draw\n";
    }
    ++frame;

    int requests = 0, uploads = 0, entries = 0, ready = 0;
    m_workspace->tile_load_stats(requests, uploads, entries, &ready);
    double sec = std::chrono::duration<double>(clock::now() - t0).count();

    if (frame <= 10 || (frame <= 120 && frame % 15 == 0) || frame % 60 == 0) {
      std::cout << "[open-timing] frame " << frame
                << " t=" << sec << "s"
                << " req=" << requests
                << " upload_q=" << uploads
                << " ready=" << ready
                << " cache=" << entries << "\n";
      if (requests > 0) {
        m_workspace->print_tile_status(24);
      }
    }
    if (!logged_first_ready && ready > 0) {
      logged_first_ready = true;
      std::cout << "[open-timing] first_ready_surface t=" << sec << "s"
                << " ready=" << ready << "\n";
    }
    if (requests > 0) {
      saw_requests = true;
    }
    if (saw_requests && !logged_idle && requests == 0 && uploads == 0) {
      logged_idle = true;
      std::cout << "[open-timing] pending_idle t=" << sec << "s"
                << " ready=" << ready
                << " cache=" << entries
                << " (no outstanding tile requests/uploads)\n";
    }
  }

  // Per-frame phase breakdown for zoom/pan jank (GALAPIX_FRAME_TIMING=1).
  // Logs slow frames always (>16ms) and a periodic summary every 60 frames.
  if (frame_timing && m_workspace) {
    static int ft_frame = 0;
    static bool ft_inited = false;
    ++ft_frame;
    if (!ft_inited) {
      ft_inited = true;
      std::cout << "[frame-timing] enabled: logs frames >16ms and every 60th "
                   "frame (pump/prepare/draw ms, uploads, new reqs, queue)\n";
    }
    double const ms_total =
      std::chrono::duration<double, std::milli>(clock::now() - t_frame0).count();
    int requests = 0, upload_q = 0, entries = 0, ready = 0;
    m_workspace->tile_load_stats(requests, upload_q, entries, &ready);
    int const uploads = ImageTiles::frame_uploads();
    static std::uint64_t last_issued = 0;
    std::uint64_t const issued = tile_lod::scheduler_stats().issued_total;
    int const new_reqs = static_cast<int>(issued - last_issued);
    last_issued = issued;
#ifdef HAVE_THUMTOO
    int const cb_q = ThumtooCallbackQueue::instance().size();
#else
    int const cb_q = 0;
#endif
    bool const slow = ms_total > 16.0;
    bool const periodic = (ft_frame % 60 == 0);
    if (slow || periodic || ft_frame <= 5) {
      std::cout << "[frame-timing] f=" << ft_frame
                << " total=" << ms_total << "ms"
                << " pump=" << ms_pump << "ms"
                << " prepare=" << ms_prepare << "ms"
                << " draw=" << ms_draw << "ms"
                << " scale=" << m_state.get_scale()
                << " upl=" << uploads
                << " new_req=" << new_reqs
                << " req=" << requests
                << " upload_q=" << upload_q
                << " ready=" << ready
                << " cache=" << entries
                << " cb_q=" << cb_q
                << (slow ? " SLOW" : "")
                << "\n";
    }
  }
}

void
Viewer::update(float delta)
{
  if (is_touch_coasting()) {
    float const decay = std::exp(-kTouchPanDeceleration * delta);
    float const distance = -std::expm1(-kTouchPanDeceleration * delta) / kTouchPanDeceleration;
    m_state.set_offset(Vector2f(m_state.get_offset().as_vec() + m_touch_pan_velocity * distance));
    m_touch_pan_velocity *= decay;
  }

#ifdef HAVE_THUMTOO
  process_pending_opens();

  if (m_workspace->tick_size_probe()) {
    // all sizes known: lay out with the real aspect ratios
    layout_tight();
    zoom_to_selection();
  }
#endif
  m_workspace->update(delta);

  for (ToolDrag& drag : m_buttons) {
    tool_update(*this, drag, m_mouse_pos, delta);
  }

  tool_update(*this, m_key_zoom_in, m_mouse_pos, delta);
  tool_update(*this, m_key_zoom_out, m_mouse_pos, delta);
}

void
Viewer::on_mouse_motion(Vector2i const& pos, Vector2i const& rel)
{
  m_mouse_pos = pos;

  for (ToolDrag& drag : m_buttons) {
    tool_move(*this, drag, m_mouse_pos, rel);
  }

  tool_move(*this, m_key_view_rotate, m_mouse_pos, rel);
}

void
Viewer::on_mouse_button_down(Vector2i const& pos, MouseButton btn)
{
  m_mouse_pos = pos;

  auto const index = static_cast<size_t>(btn) - 1;
  if (index < m_buttons.size()) {
    tool_down(*this, m_buttons[index], pos);
  }
}

void
Viewer::on_mouse_button_up(Vector2i const& pos, MouseButton btn)
{
  m_mouse_pos = pos;

  auto const index = static_cast<size_t>(btn) - 1;
  if (index < m_buttons.size()) {
    tool_up(*this, m_buttons[index], pos);
  }
}

void
Viewer::on_finger_down(std::int64_t id, Vector2f const& pos, std::chrono::nanoseconds time)
{
  m_touch_pan_velocity = glm::vec2(0.0f);
  m_touch_sample_time = time;
#ifdef GALAPIX_BUILTIN_ONLY
  if (!m_touch.active() && m_touch_drag.kind != ToolKind::None) {
    m_touch_tool_finger = id;
    tool_down(*this, m_touch_drag,
              Vector2i(static_cast<int>(pos.x()), static_cast<int>(pos.y())));
  } else {
    m_touch_drag.active = false;
    m_touch_tool_finger.reset();
  }
#endif
  m_touch.finger_down(id, pos);
}

void
Viewer::on_finger_motion(std::int64_t id, Vector2f const& pos, std::chrono::nanoseconds time)
{
  if (std::optional<TouchDelta> const delta = m_touch.finger_motion(id, pos)) {
    auto const old_offset = m_state.get_offset().as_vec();
#ifdef GALAPIX_BUILTIN_ONLY
    if (m_touch_tool_finger == id) {
      Vector2i const pixel(static_cast<int>(pos.x()), static_cast<int>(pos.y()));
      auto const relative = pixel.as_vec() - m_touch_drag.mouse_pos.as_vec();
      tool_move(*this, m_touch_drag, pixel, Vector2i(relative));
      if (m_touch_drag.kind != ToolKind::Pan) {
        return;
      }
    } else
#endif
    {
      m_state.pinch(delta->from, delta->to, delta->zoom,
                    m_rotation_locked ? 0.0f : delta->angle);
    }

    if (m_touch.finger_count() == 1) {
      auto const elapsed = time - m_touch_sample_time;
      m_touch_sample_time = time;
      if (elapsed >= kTouchPanSampleTimeout) {
        m_touch_pan_velocity = glm::vec2(0.0f);
        return;
      }
      float const seconds = std::max(0.001f, std::chrono::duration<float>(elapsed).count());
      auto const displacement = m_state.get_offset().as_vec() - old_offset;
      float const speed = glm::length(displacement) / seconds;
      m_touch_pan_velocity = displacement * (kTouchPanMaxSpeed / std::max(speed, kTouchPanMaxSpeed)) / seconds;
    }
  }
}

void
Viewer::on_finger_up(std::int64_t id, std::chrono::nanoseconds time)
{
  if (!m_touch.has_finger(id)) {
    return;
  }

#ifdef GALAPIX_BUILTIN_ONLY
  if (m_touch_tool_finger == id) {
    m_touch_tool_finger.reset();
    tool_up(*this, m_touch_drag, m_touch_drag.mouse_pos);
  }
#endif
  m_touch.finger_up(id);
  if (m_touch.active() || time - m_touch_sample_time >= kTouchPanSampleTimeout) {
    m_touch_pan_velocity = glm::vec2(0.0f);
  }
  m_touch_sample_time = time;
}

void
Viewer::cancel_touch()
{
  m_touch.cancel();
  m_touch_pan_velocity = glm::vec2(0.0f);
#ifdef GALAPIX_BUILTIN_ONLY
  m_touch_drag.active = false;
  m_touch_tool_finger.reset();
#endif
}

void
Viewer::on_key_up(Key key)
{
  switch(key)
  {
    case Key::ZOOM_OUT:
      tool_up(*this, m_key_zoom_out, m_mouse_pos);
      break;

    case Key::ZOOM_IN:
      tool_up(*this, m_key_zoom_in, m_mouse_pos);
      break;

    case Key::ROTATE:
      tool_up(*this, m_key_view_rotate, m_mouse_pos);
      break;

    default:
      break;
  }
}

void
Viewer::on_key_down(Key key)
{
  switch(key)
  {
    case Key::ZOOM_OUT:
      tool_down(*this, m_key_zoom_out, m_mouse_pos);
      break;

    case Key::ZOOM_IN:
      tool_down(*this, m_key_zoom_in, m_mouse_pos);
      break;

    case Key::ROTATE:
      tool_down(*this, m_key_view_rotate, m_mouse_pos);
      break;

    default:
      break;
  }
}

bool
Viewer::is_touch_coasting() const
{
  return !m_touch.active() &&
    glm::dot(m_touch_pan_velocity, m_touch_pan_velocity) >= kTouchPanMinSpeed * kTouchPanMinSpeed;
}

bool
Viewer::is_active() const
{
  return
    is_touch_coasting() ||
    std::any_of(m_buttons.begin(), m_buttons.end(), tool_animating) ||
    tool_animating(m_key_zoom_in) ||
    tool_animating(m_key_zoom_out);
}

void
Viewer::set_grid(Vector2f const& offset, Sizef const& size)
{
  if (m_pin_grid)
  {
    m_grid_offset = offset;
    m_grid_size   = size;
  }
  else
  {
    m_grid_offset = offset.as_vec() * m_state.get_scale() + m_state.get_offset().as_vec();
    m_grid_size   = size * m_state.get_scale() ;
  }
}

void
Viewer::set_tools(ToolSet const& tools)
{
  log_info("{} tools selected", tools.name);
  // A drag in progress ends with the tool change
  m_buttons = {ToolDrag{tools.left}, ToolDrag{tools.middle}, ToolDrag{tools.right}};
#ifdef GALAPIX_BUILTIN_ONLY
  // The Pan tool keeps the normal touch gesture instead of left-button zoom.
  m_touch_drag = ToolDrag{tools.left == ToolKind::ZoomIn ? ToolKind::None : tools.left};
  m_touch_tool_finger.reset();
#endif
}

void
Viewer::increase_contrast()
{
  //contrast += 0.1f;
  m_contrast *= 1.1f;
  log_info("Contrast: {}", m_contrast);
  //Framebuffer::apply_gamma_ramp(m_contrast, m_brightness, m_gamma);
}

void
Viewer::decrease_contrast()
{
  //contrast -= 0.1f;
  m_contrast /= 1.1f;
  log_info("Contrast: {}", m_contrast);
  //Framebuffer::apply_gamma_ramp(m_contrast, m_brightness, m_gamma);
}

void
Viewer::increase_brightness()
{
  m_brightness += 0.03f;
  log_info("Brightness: {}", m_brightness);
  //Framebuffer::apply_gamma_ramp(m_contrast, m_brightness, m_gamma);
}

void
Viewer::decrease_brightness()
{
  m_brightness -= 0.03f;
  log_info("Brightness: {}", m_brightness);
  //Framebuffer::apply_gamma_ramp(m_contrast, m_brightness, m_gamma);
}

void
Viewer::increase_gamma()
{
  m_gamma *= 1.1f;
  log_info("Gamma: {}", m_gamma);
  //Framebuffer::apply_gamma_ramp(m_contrast, m_brightness, m_gamma);
}

void
Viewer::decrease_gamma()
{
  m_gamma /= 1.1f;
  log_info("Gamma: {}", m_gamma);
  //Framebuffer::apply_gamma_ramp(m_contrast, m_brightness, m_gamma);
}

void
Viewer::reset_gamma()
{
  m_brightness = 0.0f;
  m_contrast   = 1.0f;
  m_gamma      = 1.0f;
  //Framebuffer::apply_gamma_ramp(m_contrast, m_brightness, m_gamma);
}

void
Viewer::toggle_grid()
{
  m_draw_grid = !m_draw_grid;
  log_info("Draw Grid: {}", m_draw_grid);
}

void
Viewer::layout_auto()
{
  m_workspace->layout_aspect(static_cast<float>(m_size.width()),
                             static_cast<float>(m_size.height()));
}

void
Viewer::layout_random()
{
  m_workspace->layout_random();
}

void
Viewer::layout_solve_overlaps()
{
  m_workspace->solve_overlaps();
}

void
Viewer::layout_spiral()
{
  m_workspace->layout_spiral();
}

void
Viewer::layout_tight()
{
  m_workspace->layout_tight(static_cast<float>(m_size.width()),
                            static_cast<float>(m_size.height()));
}

void
Viewer::layout_vertical()
{
  m_workspace->layout_vertical();
}

void
Viewer::toggle_pinned_grid()
{
  m_pin_grid = !m_pin_grid;
  log_info("Pin Grid: {}", m_pin_grid);
  if (!m_pin_grid)
  {
    m_grid_offset = m_grid_offset.as_vec() * m_state.get_scale() + m_state.get_offset().as_vec();
    m_grid_size   = m_grid_size * m_state.get_scale();
  }
  else
  {
    m_grid_offset = (m_grid_offset.as_vec() - m_state.get_offset().as_vec()) / m_state.get_scale();
    m_grid_size   = m_grid_size / m_state.get_scale();
  }
}

void
Viewer::toggle_background_color(bool backwards)
{
  if (backwards)
  {
    m_background_color -= 1;
    if (m_background_color < 0) {
      m_background_color = static_cast<int>(m_background_colors.size()) - 1;
    }
  }
  else
  {
    m_background_color += 1;
    if (m_background_color >= static_cast<int>(m_background_colors.size())) {
      m_background_color = 0;
    }
  }
}

void
Viewer::zoom_home()
{
  m_state.set_offset(Vector2f(0.0f, 0.0f));
  m_state.set_angle(0.0f);
  m_state.set_scale(1.0f);
}

void
Viewer::zoom_to_selection()
{
  if (!m_workspace->selection_empty())
  {
    m_state.zoom_to(m_size, m_workspace->get_selection_rect());
  }
  else
  {
    m_state.zoom_to(m_size, m_workspace->get_bounding_rect());
  }
}

void
Viewer::rotate_view_90()
{
  m_state.rotate(90.0f);
}

void
Viewer::rotate_view_270()
{
  m_state.rotate(-90.0f);
}

void
Viewer::delete_selection()
{
  m_workspace->delete_selection();
}

void
Viewer::reset_view_rotation()
{
  m_state.set_angle(0.0f);
}

void
Viewer::set_rotation_locked(bool locked)
{
  m_rotation_locked = locked;
  if (locked) {
    reset_view_rotation();
  }
  redraw();
}

void
Viewer::toggle_trackball_mode()
{
  m_trackball_mode = !m_trackball_mode;

  if (m_trackball_mode)
  {
    log_info("Trackball mode active, press 't' to leave");
    m_system.set_trackball_mode(true);
  }
  else
  {
    log_info("Trackball mode deactivated");
    m_system.set_trackball_mode(false);
  }
}

bool
Viewer::get_trackball_mode() const
{
  return m_trackball_mode;
}

#ifdef HAVE_THUMTOO
void
Viewer::load()
{
  ImageOpener const opener(m_job_manager, m_thumtoo);
  m_workspace->load("/tmp/workspace-dump.galapix", opener);
  opener.start_size_probe(*m_workspace);
}

#endif

void
Viewer::save()
{
  std::ofstream out("/tmp/workspace-dump.galapix");
  m_workspace->save(out);
  out.close();
}

void
Viewer::refresh_selection()
{
  // FIXME: Not implemented, reload the selected images from their source
  // (WorkspaceItem::refresh() was never implemented either). Make force on
  // Shift-F5 and normal F5 only refresh if the file changed.
  log_info("Viewer::refresh_selection(): not implemented");
}

void
Viewer::clear_cache()
{
  log_info("Workspace: Clearing cache");
  m_workspace->clear_cache();
}

void
Viewer::cleanup_cache()
{
  log_info("Workspace: Cache Cleanup");
  m_workspace->cache_cleanup();
}

void
Viewer::sort_reverse_image_list()
{
  log_info("Workspace: Reverse Sorting");
  m_workspace->sort_reverse();
}

void
Viewer::sort_image_list()
{
  log_info("Workspace: Sorting");
  m_workspace->sort();
}

void
Viewer::shuffle_image_list()
{
  log_info("Workspace: Random Shuffle");
  m_workspace->random_shuffle();
}

void
Viewer::isolate_selection()
{
  m_workspace->isolate_selection();
}

void
Viewer::print_images()
{
  Rectf cliprect = m_state.screen2world(Rect(m_size));
  m_workspace->print_images(cliprect);
}

void
Viewer::print_info()
{
  Rectf cliprect = m_state.screen2world(Rect(m_size));
  m_workspace->print_info(cliprect);
}

void
Viewer::print_state()
{
  // User-facing status (key "l"): use stdout like print_images/print_info.
  // log_info is silent unless --verbose / --debug.
  std::cout << "-- Viewer state -----------------------------------------" << std::endl;
  std::cout << "  offset: (" << m_state.get_offset().x() << ", "
            << m_state.get_offset().y() << ")  scale: "
            << m_state.get_scale() << std::endl;
  if (m_workspace) {
    int requests = 0;
    int uploads = 0;
    int cache_entries = 0;
    m_workspace->tile_load_stats(requests, uploads, cache_entries);
    std::cout << "  tiles: queued=" << requests
              << "  pending_uploads=" << uploads
              << "  cells=" << cache_entries << std::endl;
    int loading = 0, complete = 0, degraded = 0, error = 0;
    m_workspace->tile_phase_stats(loading, complete, degraded, error);
    std::cout << "  visible images: loading=" << loading
              << "  complete=" << complete
              << "  degraded=" << degraded
              << "  error=" << error << std::endl;
    m_workspace->print_tile_status(16);
  } else {
    std::cout << "  workspace: (none)" << std::endl;
  }
#if defined(HAVE_THUMTOO)
  std::cout << "  thumtoo callback queue: "
            << ThumtooCallbackQueue::instance().size() << std::endl;
#endif
  std::cout << "--------------------------------------------------------" << std::endl;
}

void
Viewer::reshape(Size const& size)
{
  m_size = size;
}


#ifdef HAVE_THUMTOO
std::size_t
Viewer::open_server_images(std::shared_ptr<thumtoo::Client> const& client,
                           std::vector<std::string> const& uris)
{
  std::size_t added = 0;
  for (auto const& uri : uris) {
    auto const url = url_from_thumtoo_uri(uri);
    auto const size = client->get_size(uri);
    if (!url || !size) {
      continue;
    }

    if (auto provider = ThumtooTileProvider::create_from_size(
          client, uri, size->width, size->height)) {
      m_workspace->add_image(*url, std::move(provider));
      ++added;
    }
  }

  if (added > 0) {
    layout_tight();
    zoom_to_selection();
    redraw();
  }
  return added;
}

void
Viewer::open_paths(std::vector<std::string> const& paths)
{
  if (!m_workspace || paths.empty()) {
    return;
  }

  // Source volumes (USB) may take 10–30s to spin up. Never stat, open, or
  // expand archives/PDFs on the GUI thread — do that on a worker and only
  // attach Images on the main thread via process_pending_opens().
  std::vector<std::string> paths_copy = paths;
#ifdef HAVE_THUMTOO
  if (!m_thumtoo) {
    thumtoo::image_library_init();
    std::filesystem::path cache;
    if (char const* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) {
      cache = std::filesystem::path(xdg) / "thumtoo";
    } else if (char const* home = std::getenv("HOME"); home && *home) {
      cache = std::filesystem::path(home) / ".cache" / "thumtoo";
    } else {
      cache = std::filesystem::path(".cache") / "thumtoo";
    }
    // Client::open hits local XDG cache only (not the source volume).
    m_thumtoo = thumtoo::Client::open(
      cache, ThumtooCallbackQueue::instance().make_executor());
  }
#endif

  std::thread([this, paths_copy = std::move(paths_copy)]() {
    std::vector<std::string> out_uris;
    try {
      std::vector<URL> urls;
      for (std::string const& raw : paths_copy) {
        if (raw.empty()) {
          continue;
        }
        std::string path = raw;
        if (path.rfind("file://", 0) == 0) {
          path = path.substr(7);
          if (path.size() >= 2 && path[0] == '/' && path[1] == '/') {
            path = path.substr(1);
          }
        }
        try {
          if (std::filesystem::is_directory(path)) {
            Filesystem::generate_image_file_list(path, urls);
          } else if (std::filesystem::is_regular_file(path) || URL::is_url(raw)) {
            if (URL::is_url(raw) && raw.rfind("file://", 0) != 0) {
              urls.push_back(URL::from_string(raw));
            } else {
              urls.push_back(URL::from_filename(path));
            }
          } else {
            log_info("open_paths: skip missing path {}", path);
          }
        } catch (std::exception const& err) {
          log_info("open_paths: {}: {}", path, err.what());
        }
      }

#ifdef HAVE_THUMTOO
      for (URL const& u : urls) {
        if (!u.has_stdio_name()) {
          out_uris.push_back(u.str());
          continue;
        }
        std::filesystem::path const abspath =
          std::filesystem::absolute(u.get_stdio_name());
        // Extension heuristics only when file missing still allow URL pass-through
        if (!std::filesystem::is_regular_file(abspath)) {
          out_uris.push_back(u.str());
          continue;
        }
        // PDF / DjVu / EPUB / archive — single expansion path (includes //epub:).
        {
          auto expanded = thumtoo::expand_media_uris(abspath, 512);
          if (!expanded.empty()) {
            for (auto& uri : expanded) {
              out_uris.push_back(std::move(uri));
            }
            continue;
          }
        }
        out_uris.push_back(u.str());
      }
#else
      for (URL const& u : urls) {
        out_uris.push_back(u.str());
      }
#endif
    } catch (std::exception const& err) {
      log_error("open_paths worker: {}", err.what());
    } catch (...) {
      log_error("open_paths worker: unknown error");
    }

    if (out_uris.empty()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(m_pending_open_mu);
      m_pending_open_batches.push_back(std::move(out_uris));
    }
    redraw();
  }).detach();
}

void
Viewer::process_pending_opens()
{
  std::vector<std::vector<std::string> > batches;
  {
    std::lock_guard<std::mutex> lock(m_pending_open_mu);
    if (m_pending_open_batches.empty()) {
      return;
    }
    batches.swap(m_pending_open_batches);
  }

  ImageOpener const opener(m_job_manager, m_thumtoo);
  int added = 0;
  for (auto& batch : batches) {
    for (std::string const& uri_str : batch) {
      URL const u = URL::is_url(uri_str) ? URL::from_string(uri_str)
                                         : URL::from_filename(uri_str);
      if (opener.open(*m_workspace, u) != entt::null) {
        ++added;
      }
    }
  }
  opener.start_size_probe(*m_workspace);

  if (added > 0) {
    log_info("open_paths: added {} item(s)", added);
    layout_tight();
    zoom_to_selection();
    redraw();
  }
}


#endif

} // namespace galapix

/* EOF */
