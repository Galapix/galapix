// Galapix - an image viewer for large image collections
// Copyright (C) 2008-2026 Ingo Ruhnke <grumbel@gmail.com>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

#ifndef HEADER_GALAPIX_APP_IMGUI_OVERLAY_HPP
#define HEADER_GALAPIX_APP_IMGUI_OVERLAY_HPP

#include <SDL3/SDL.h>
#include <optional>
#include <array>
#include <chrono>
#include <deque>
#include <string>

#if defined(HAVE_THUMTOO) || defined(GALAPIX_ANDROID_SERVER)
#include <future>
#include <memory>
#include <vector>

#ifdef GALAPIX_ANDROID_SERVER
#include <thumtoo/remote.hpp>
#endif

namespace thumtoo { class Client; class RemoteCache; }
#endif

#include "app/key_bindings.hpp"

namespace galapix {

class Viewer;

/** Dear ImGui chrome (toolbar + optional status/help) on the SDL OpenGL viewer.
 *
 *  Toggle all chrome with Tab or F1. Status and Help panels are hidden by
 *  default and each has its own toolbar button.
 */
class ImguiOverlay
{
public:
  ImguiOverlay();
#ifdef HAVE_THUMTOO
  void set_server_query(std::string const& url, std::vector<std::string> const& patterns);
#endif
  ~ImguiOverlay();

  bool init(SDL_Window* window, SDL_GLContext gl_context);
  void shutdown();

  bool visible() const { return m_visible; }
  void set_visible(bool v) { m_visible = v; }
  void toggle() { m_visible = !m_visible; }

  /** Feed SDL events. Returns true if ImGui wants to capture this event. */
  bool process_event(SDL_Event const& event);

  bool process_touch(Uint32 type, SDL_FingerID id, float x, float y);
  void cancel_touch();

  void begin_frame();
  void draw_status(Viewer& viewer);

  /** Shortcuts listed (and clickable) in the Help panel */
  void set_key_bindings(KeyBindings const* bindings) { m_key_bindings = bindings; }
  void end_frame();

  bool want_capture_mouse() const;

  /** True if a window drawn last frame covers the window position
      (x, y). Touch events need this: unlike the mouse they arrive
      without hover and WantCaptureMouse lags a frame behind. */
  bool hit_test(float x, float y) const;
  bool want_capture_keyboard() const;

  /** Queue a short-lived on-screen toast (also still printed to stdout by callers).
      Safe from the main/GUI thread only. Visible even when Tab/F1 chrome is hidden. */
  static void notify(std::string message, float duration_seconds = 3.0f);

private:
  struct Icon
  {
    unsigned id = 0; // GLuint
    int w = 0;
    int h = 0;
  };

  enum class IconId
  {
    Pan = 0,
    ZoomRect,
    GridTool,
    Move,
    Grid,
    GridPin,
    LayoutRegular,
    LayoutTight,
    LayoutRandom,
    LayoutSolve,
    LayoutSpiral,
    LayoutVertical,
    Status,
    Help,
    Count
  };

  bool load_icons();
  void destroy_icons();
  static std::string data_root();
  bool load_icon_png(IconId id, std::string const& filename);

  /** Toolbar ImageButton (or letter fallback) that toggles a panel flag. */
  void panel_toggle_btn(IconId id, char const* id_str, char const* tip_on,
                        char const* tip_off, bool& visible_flag);

  void draw_status_panel(Viewer& viewer);
  void draw_help_panel(Viewer& viewer);
  void draw_toasts();

#if defined(HAVE_THUMTOO) || defined(GALAPIX_ANDROID_SERVER)
#ifdef GALAPIX_ANDROID_SERVER
  using ServerClient = thumtoo::RemoteCache;
  using ServerRow = thumtoo::RemoteInfo;
#else
  using ServerClient = thumtoo::Client;
  using ServerRow = std::string;
#endif
  struct ServerCatalog
  {
    std::shared_ptr<ServerClient> client;
    std::vector<ServerRow> rows;
  };

  void draw_server_panel();
  void start_server_query(bool save_settings);
  void poll_server_connection(Viewer& viewer);

  bool m_server_visible = false;
  std::array<char, 4096> m_server_url{};
  std::array<char, 4096> m_server_pattern{};
  std::shared_ptr<ServerClient> m_server_client{};
  std::string m_connected_server_url{};
  bool m_save_server_settings = false;
  std::string m_server_status;
  std::future<ServerCatalog> m_server_connection;
#endif

  struct Toast
  {
    std::string text;
    std::chrono::steady_clock::time_point expires;
  };

  struct ToolbarSwipe
  {
    SDL_FingerID finger;
    float x;
    float y;
    bool show;
  };

  std::optional<ToolbarSwipe> m_toolbar_swipe;
  std::optional<SDL_FingerID> m_touch_finger;
  bool m_initialized = false;
  bool m_visible = true;
  bool m_status_visible = false; // runtime stats; toolbar toggle
  bool m_help_visible = false;   // keyboard shortcuts; toolbar toggle
  bool m_icons_loaded = false;
  std::array<Icon, static_cast<size_t>(IconId::Count)> m_icons{};
  std::deque<Toast> m_toasts;
  KeyBindings const* m_key_bindings = nullptr;

  static ImguiOverlay* s_instance;
  static constexpr size_t kMaxToasts = 8;

public:
  ImguiOverlay(ImguiOverlay const&) = delete;
  ImguiOverlay& operator=(ImguiOverlay const&) = delete;
};

} // namespace galapix

#endif

/* EOF */
