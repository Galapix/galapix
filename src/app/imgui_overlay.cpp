// Galapix - an image viewer for large image collections
// Copyright (C) 2008-2026 Ingo Ruhnke <grumbel@gmail.com>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

#include "app/imgui_overlay.hpp"

#include "app/galapix_paths.hpp"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

#ifdef GALAPIX_BUILTIN_ONLY
#  include <memory>
#  include <surf/plugins/stb.hpp>
#else
#  include <SDL3_image/SDL_image.h>
#  include <xdg.h>
#endif
#ifdef HAVE_OPENGLES2
#  include <GLES2/gl2.h>
#else
#  include <GL/gl.h>
#endif
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#include <logmich/log.hpp>

#ifdef HAVE_THUMTOO
#include <thumtoo/client.hpp>
#include "thumtoo/thumtoo_callback_queue.hpp"
#elif defined(GALAPIX_ANDROID_SERVER)
#include <thumtoo/uri.hpp>
#include "remote_cache.hpp"
#endif
#if defined(HAVE_THUMTOO) || defined(GALAPIX_ANDROID_SERVER)
#include <thumtoo/remote.hpp>
#include "thumtoo/locator_pattern.hpp"
#endif

#include "galapix/server_settings.hpp"
#include "galapix/viewer.hpp"
#include "galapix/image_tiles.hpp"
#include "util/status_notify.hpp"
#include "galapix/viewer_state.hpp"
#include "galapix/workspace.hpp"

namespace galapix {

ImguiOverlay* ImguiOverlay::s_instance = nullptr;

namespace {

constexpr float toolbar_button_size = 32.0f;

float rotation_lock_height()
{
  return toolbar_button_size + 2.0f * ImGui::GetStyle().WindowPadding.y;
}

int toolbar_columns(int buttons)
{
#ifdef GALAPIX_ANDROID_SERVER
  ++buttons;
#endif
#ifdef GALAPIX_BUILTIN_ONLY
  ImGuiStyle const& style = ImGui::GetStyle();
  float const stride = toolbar_button_size + 2.0f * style.FramePadding.y + style.ItemSpacing.y;
  float const height = ImGui::GetIO().DisplaySize.y - rotation_lock_height() -
    2.0f * style.WindowPadding.y;
  int const rows = std::max(1, static_cast<int>((height + style.ItemSpacing.y) / stride));
  return (buttons + rows - 1) / rows;
#else
  static_cast<void>(buttons);
  return 1;
#endif
}

float toolbar_width(int columns)
{
  ImGuiStyle const& style = ImGui::GetStyle();
  float button = toolbar_button_size + 2.0f * style.FramePadding.x;
  float min_width = 48.0f;
#if defined(HAVE_THUMTOO) || defined(GALAPIX_ANDROID_SERVER)
  min_width = ImGui::CalcTextSize("Server").x +
    2.0f * (style.FramePadding.x + style.WindowPadding.x);
#endif
#ifdef GALAPIX_ANDROID_SERVER
  button = std::max(button, min_width - 2.0f * style.WindowPadding.x);
#endif
  float const lock_width = ImGui::CalcTextSize("Unlock").x +
    2.0f * (style.FramePadding.x + style.WindowPadding.x);
  return std::max({min_width, lock_width, 2.0f * style.WindowPadding.x +
    static_cast<float>(columns) * button +
    static_cast<float>(columns - 1) * style.ItemSpacing.x});
}

char const* icon_file(int index)
{
  static char const* names[] = {
    "pan_tool.png",
    "zoom_rect_tool.png",
    "grid_tool.png",
    "move_tool.png",
    "grid.png",
    "grid_pin.png",
    "layout_regular.png",
    "layout_tight.png",
    "layout_random.png",
    "layout_solve.png",
    "layout_spiral.png",
    "layout_vertical.png",
    "status.png",
    "help.png",
  };
  return names[index];
}

#ifndef __ANDROID__
std::filesystem::path
executable_dir()
{
  char buf[4096];
  ssize_t const n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) {
    return {};
  }
  buf[n] = '\0';
  return std::filesystem::path(buf).parent_path();
}
#endif

} // namespace

ImguiOverlay::ImguiOverlay() :
#if defined(HAVE_THUMTOO) || defined(GALAPIX_ANDROID_SERVER)
  m_server_status(),
  m_server_connection(),
#endif
  m_touch_finger(),
  m_initialized(false),
  m_visible(true),
  m_status_visible(false),
  m_help_visible(false),
  m_icons_loaded(false),
  m_icons{},
  m_toasts()
{}

ImguiOverlay::~ImguiOverlay()
{
  shutdown();
}

std::string
ImguiOverlay::data_root()
{
#ifdef __ANDROID__
  // SDL resolves relative paths inside the APK assets.
  return {};
#else
  if (char const* env = std::getenv("GALAPIX_DATADIR"); env && *env) {
    return env;
  }
  // Build-tree default from CMake (generated PNG icons live here).
#ifdef GALAPIX_DEFAULT_DATADIR
  {
    std::filesystem::path const built = GALAPIX_DEFAULT_DATADIR;
    if (std::filesystem::is_directory(built / "icons" / "hicolor")) {
      return built.string();
    }
  }
#endif
  auto has_action_icons = [](std::filesystem::path const& root) {
    return std::filesystem::is_directory(
      root / "icons" / "hicolor" / "24x24" / "actions");
  };
  if (char const* src = std::getenv("GALAPIX_SOURCE"); src && *src) {
    std::filesystem::path p = std::filesystem::path(src) / "data";
    if (has_action_icons(p)) {
      return p.string();
    }
  }
  if (has_action_icons("data")) {
    return "data";
  }
  // Installed package: $prefix/bin/galapix → $prefix/share/galapix
  std::filesystem::path const exe = executable_dir();
  if (!exe.empty()) {
    std::filesystem::path const share = exe.parent_path() / "share" / "galapix";
    if (std::filesystem::is_directory(share / "icons" / "hicolor" / "24x24" / "actions")) {
      return share.string();
    }
  }
  return "/usr/local/share/galapix";
#endif
}

bool
ImguiOverlay::load_icon_png(IconId id, std::string const& filename)
{
  std::filesystem::path const path =
    std::filesystem::path(data_root()) / "icons" / "hicolor" / "24x24" / "actions" / filename;

#ifdef GALAPIX_BUILTIN_ONLY
  size_t length = 0;
  std::unique_ptr<void, decltype(&SDL_free)> bytes(SDL_LoadFile(path.string().c_str(), &length), SDL_free);
  if (!bytes) {
    log_warn("ImGui icon load failed: {} ({})", path.string(), SDL_GetError());
    return false;
  }
  surf::SoftwareSurface rgba;
  try {
    rgba = surf::convert(surf::stb::load_from_mem(
      {static_cast<std::uint8_t const*>(bytes.get()), length}), surf::PixelFormat::RGBA8);
  } catch (std::exception const& error) {
    log_warn("ImGui icon decode failed: {} ({})", path.string(), error.what());
    return false;
  }
  int const width = rgba.get_width();
  int const height = rgba.get_height();
  void const* pixels = rgba.get_data();
#else
  SDL_Surface* surface = IMG_Load(path.string().c_str());
  if (!surface) {
    log_warn("ImGui icon load failed: {} ({})", path.string(), SDL_GetError());
    return false;
  }

  SDL_Surface* rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(surface);
  if (!rgba) {
    log_warn("ImGui icon convert failed: {}", path.string());
    return false;
  }

  int const width = rgba->w;
  int const height = rgba->h;
  void const* pixels = rgba->pixels;
#endif

  GLuint tex = 0;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  // GLES 2.0 has no GL_UNPACK_ROW_LENGTH (desktop / some ES extensions only).
#ifdef GL_UNPACK_ROW_LENGTH
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, pixels);
  glBindTexture(GL_TEXTURE_2D, 0);

  Icon& icon = m_icons[static_cast<size_t>(id)];
  icon.id = tex;
  icon.w = width;
  icon.h = height;
#ifndef GALAPIX_BUILTIN_ONLY
  SDL_DestroySurface(rgba);
#endif
  log_info("ImGui icon loaded: {} ({}x{}, tex={})", path.string(), icon.w, icon.h, icon.id);
  return true;
}

bool
ImguiOverlay::load_icons()
{
  destroy_icons();
  bool any = false;
  for (int i = 0; i < static_cast<int>(IconId::Count); ++i) {
    auto id = static_cast<IconId>(i);
    if (load_icon_png(id, icon_file(i))) {
      any = true;
    }
  }
  m_icons_loaded = any;
  if (!any) {
    log_warn("ImGui: no tool icons loaded (data_root={})", data_root());
  }
  return any;
}

void
ImguiOverlay::destroy_icons()
{
  for (Icon& icon : m_icons) {
    if (icon.id) {
      GLuint tex = icon.id;
      glDeleteTextures(1, &tex);
      icon = {};
    }
  }
  m_icons_loaded = false;
}

bool
ImguiOverlay::init(SDL_Window* window, SDL_GLContext gl_context)
{
  if (m_initialized || !window || !gl_context) {
    return false;
  }

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();

#ifdef GALAPIX_BUILTIN_ONLY
  io.IniFilename = nullptr;
#else
  // Persist layout under XDG config (not cwd). Keep the string alive for
  // the whole ImGui context lifetime.
  {
    namespace fs = std::filesystem;
    fs::path cfg_dir = xdg::config().home() / "galapix";
    std::error_code ec;
    fs::create_directories(cfg_dir, ec);
    if (ec) {
      log_warn("Could not create ImGui config dir {}: {}", cfg_dir.string(), ec.message());
    }
    static std::string ini_path = (cfg_dir / "imgui.ini").string();
    io.IniFilename = ini_path.c_str();
    log_info("ImGui settings: {}", ini_path);
  }
#endif

  // Do not enable keyboard nav: it sets WantCaptureKeyboard whenever an
  // ImGui window is focused (e.g. after a toolbar/help click) and would
  // swallow Viewer shortcuts until the user clicks the canvas again.
  io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;

  ImGui::StyleColorsDark();
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding = 0.0f;
  style.FrameRounding = 4.0f;
  style.WindowBorderSize = 0.0f;
  style.WindowPadding = ImVec2(6.0f, 8.0f);
  style.ItemSpacing = ImVec2(4.0f, 6.0f);

  if (!ImGui_ImplSDL3_InitForOpenGL(window, gl_context)) {
    ImGui::DestroyContext();
    return false;
  }
  // GLES 2.0 → GLSL ES 1.00; desktop GL 3.x → GLSL 130 (matches wst GL 3.3 core).
#ifdef HAVE_OPENGLES2
  char const* glsl_version = "#version 100";
#else
  char const* glsl_version = "#version 130";
#endif
  if (!ImGui_ImplOpenGL3_Init(glsl_version)) {
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    return false;
  }

  // GL context is current; upload icon textures now.
  load_icons();
  m_initialized = true;
  s_instance = this;
#ifdef GALAPIX_ANDROID_SERVER
  auto const settings = ServerSettings::load();
  if (thumtoo::is_remote_cache_url(settings.cache) &&
      settings.cache.size() < m_server_url.size() &&
      (settings.patterns.empty() || settings.patterns.front().size() < m_server_pattern.size())) {
    std::ranges::copy(settings.cache, m_server_url.begin());
    if (!settings.patterns.empty()) {
      std::ranges::copy(settings.patterns.front(), m_server_pattern.begin());
    }
    report_server_settings("Restoring", settings);
    start_server_query(false);
  }
#endif
  // Core (libgalapix) toasts go through status_notify → here.
  set_status_notify_handler([](std::string msg, float secs) {
    ImguiOverlay::notify(std::move(msg), secs);
  });
  return true;
}

void
ImguiOverlay::shutdown()
{
  if (!m_initialized) {
    return;
  }
  if (s_instance == this) {
    s_instance = nullptr;
  }
  set_status_notify_handler({});
  m_toasts.clear();
  m_toolbar_swipe.reset();
  m_touch_finger.reset();
  destroy_icons();
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  m_initialized = false;
}

bool
ImguiOverlay::process_event(SDL_Event const& event)
{
  if (!m_initialized) {
    return false;
  }
  ImGui_ImplSDL3_ProcessEvent(&event);
  ImGuiIO const& io = ImGui::GetIO();
  if (event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
      event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_MOUSE_WHEEL) {
    return m_visible && io.WantCaptureMouse;
  }
  // Only swallow keyboard when ImGui actually needs text entry (none yet).
  // WantCaptureKeyboard alone is true after focusing toolbar/help windows and
  // would block Viewer shortcuts (p/z/1–6/…) until the canvas is re-clicked.
  if (event.type == SDL_EVENT_TEXT_INPUT) {
    return m_visible && io.WantTextInput;
  }
  if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
    return m_visible && io.WantTextInput;
  }
  return false;
}

bool
ImguiOverlay::process_touch(Uint32 type, SDL_FingerID id, float x, float y)
{
  constexpr float edge_width = 24.0f;
  constexpr float swipe_distance = 32.0f;

  if (!m_initialized) {
    return false;
  }

  if (type == SDL_EVENT_FINGER_DOWN && !m_toolbar_swipe && !m_touch_finger) {
    if (!m_visible && x >= 0.0f && x < edge_width) {
      m_toolbar_swipe = ToolbarSwipe{id, x, y, true};
      return true;
    }
    if (m_visible) {
      ImVec2 const pos(x, y);
      for (char const* name : {"##toolbar", "##rotation_lock"}) {
        ImGuiWindow const* window = ImGui::FindWindowByName(name);
        if (window && window->WasActive && !window->Hidden && window->Rect().Contains(pos)) {
          m_toolbar_swipe = ToolbarSwipe{id, x, y, false};
          break;
        }
      }
    }
  } else if (m_toolbar_swipe && m_toolbar_swipe->finger == id) {
    ToolbarSwipe const swipe = *m_toolbar_swipe;
    if (type == SDL_EVENT_FINGER_UP) {
      m_toolbar_swipe.reset();
      float const distance = swipe.show ? x - swipe.x : swipe.x - x;
      if (distance >= swipe_distance && distance > std::abs(y - swipe.y)) {
        cancel_touch();
        set_visible(swipe.show);
        return true;
      }
    }
    if (swipe.show) {
      return true;
    }
  }

  if (type == SDL_EVENT_FINGER_DOWN) {
    if (!hit_test(x, y)) {
      return false;
    }
    if (m_touch_finger) {
      return true;
    }
    m_touch_finger = id;
  } else if (m_touch_finger != id) {
    return false;
  }

  ImGuiIO& io = ImGui::GetIO();
  io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
  io.AddMousePosEvent(x, y);
  if (type == SDL_EVENT_FINGER_DOWN) {
    io.AddMouseButtonEvent(0, true);
  } else if (type == SDL_EVENT_FINGER_UP) {
    io.AddMouseButtonEvent(0, false);
    m_touch_finger.reset();
  }
  return true;
}

void
ImguiOverlay::cancel_touch()
{
  m_toolbar_swipe.reset();
  if (m_touch_finger) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    io.AddMouseButtonEvent(0, false);
    m_touch_finger.reset();
  }
}

bool
ImguiOverlay::hit_test(float x, float y) const
{
  if (!m_initialized || !m_visible) {
    return false;
  }
  ImGuiContext const& g = *ImGui::GetCurrentContext();
  for (ImGuiWindow const* window : g.Windows) {
    if (window->WasActive && !window->Hidden &&
        !(window->Flags & ImGuiWindowFlags_NoMouseInputs) &&
        window->Rect().Contains(ImVec2(x, y))) {
      return true;
    }
  }
  return false;
}

void
ImguiOverlay::begin_frame()
{
  if (!m_initialized) {
    return;
  }
  ImGui_ImplOpenGL3_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  ImGui::NewFrame();
}

void
ImguiOverlay::panel_toggle_btn(IconId id, char const* id_str, char const* tip_on,
                               char const* tip_off, bool& visible_flag)
{
  Icon const& icon = m_icons[static_cast<size_t>(id)];
  ImGui::PushID(id_str);
  bool pressed = false;
  ImVec2 const sz(toolbar_button_size, toolbar_button_size);
  if (icon.id) {
    ImTextureID const tex_id =
      static_cast<ImTextureID>(static_cast<std::uintptr_t>(icon.id));
    if (visible_flag) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.45f, 0.70f, 1.0f));
    }
    pressed = ImGui::ImageButton(id_str, tex_id, sz);
    if (visible_flag) {
      ImGui::PopStyleColor();
    }
  } else {
    char label[2] = { id_str[0], '\0' };
    if (visible_flag) {
      label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
    }
    pressed = ImGui::Button(label, sz);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("%s", visible_flag ? tip_on : tip_off);
  }
  if (pressed) {
    visible_flag = !visible_flag;
  }
  ImGui::PopID();
}

void
ImguiOverlay::notify(std::string message, float duration_seconds)
{
  if (!s_instance || message.empty()) {
    return;
  }
  auto const now = std::chrono::steady_clock::now();
  auto const dur = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
    std::chrono::duration<float>(duration_seconds));
  s_instance->m_toasts.push_back(Toast{std::move(message), now + dur});
  while (s_instance->m_toasts.size() > kMaxToasts) {
    s_instance->m_toasts.pop_front();
  }
  // Keep the frame loop alive so the toast can fade out without user input.
  if (Viewer* v = Viewer::current()) {
    v->redraw();
  }
}

void
ImguiOverlay::draw_toasts()
{
  if (!m_initialized) {
    return;
  }

  auto const now = std::chrono::steady_clock::now();
  while (!m_toasts.empty() && m_toasts.front().expires <= now) {
    m_toasts.pop_front();
  }
  if (m_toasts.empty()) {
    return;
  }

  ImGuiIO const& io = ImGui::GetIO();
  float const pad = 12.0f;
  float y = io.DisplaySize.y - pad;

  // Still animating — request another frame for fade/expiry.
  if (Viewer* v = Viewer::current()) {
    v->redraw();
  }

  int idx = 0;
  for (auto it = m_toasts.rbegin(); it != m_toasts.rend(); ++it, ++idx) {
    float const remaining = std::chrono::duration<float>(it->expires - now).count();
    float alpha = 1.0f;
    if (remaining < 0.5f) {
      alpha = std::max(0.0f, remaining / 0.5f);
    }

    ImVec2 const text_size = ImGui::CalcTextSize(it->text.c_str());
    float const win_w = text_size.x + 24.0f;
    float const win_h = text_size.y + 16.0f;
    y -= win_h + 6.0f;
    float const x = (io.DisplaySize.x - win_w) * 0.5f;

    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(win_w, win_h), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.82f * alpha);
    ImGuiWindowFlags const flags =
      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;

    char id[32];
    std::snprintf(id, sizeof(id), "##toast%d", idx);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 8.0f));
    if (ImGui::Begin(id, nullptr, flags)) {
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, alpha));
      ImGui::TextUnformatted(it->text.c_str());
      ImGui::PopStyleColor();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
  }
}

#if defined(HAVE_THUMTOO) || defined(GALAPIX_ANDROID_SERVER)
namespace {
constexpr int server_catalog_limit = 50'000;
}

void
ImguiOverlay::draw_server_panel()
{
  float const left = toolbar_width(toolbar_columns(static_cast<int>(IconId::Count))) + 8.0f;
  ImGui::SetNextWindowPos(ImVec2(left, 8.0f), ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(std::clamp(ImGui::GetIO().DisplaySize.x - left - 8.0f, 1.0f, 440.0f),
                                0.0f), ImGuiCond_Always);
  if (ImGui::Begin("Thumtoo Server", &m_server_visible,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
    bool const connecting = m_server_connection.valid();
    ImGui::BeginDisabled(connecting);
    ImGui::TextUnformatted("Server URL");
    ImGui::SetNextItemWidth(-1.0f);
    bool const url_submitted = ImGui::InputTextWithHint("##server_url",
      "http://HOST:PORT/?token=...",
      m_server_url.data(), m_server_url.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::TextUnformatted("Pattern");
    ImGui::SetNextItemWidth(-1.0f);
    bool const submitted = ImGui::InputTextWithHint(
      "##server_pattern", "* (all images)", m_server_pattern.data(),
      m_server_pattern.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    if ((ImGui::Button("Query") || submitted || url_submitted) && !connecting) {
      start_server_query(true);
    }
    ImGui::EndDisabled();

    if (!m_server_status.empty()) {
      ImGui::TextWrapped("%s", m_server_status.c_str());
    }
  }
  ImGui::End();
}

#ifdef HAVE_THUMTOO
void
ImguiOverlay::set_server_query(std::string const& url, std::vector<std::string> const& patterns)
{
  if (thumtoo::is_remote_cache_url(url) && url.size() < m_server_url.size()) {
    std::ranges::copy(url, m_server_url.begin());
    if (!patterns.empty() && patterns.front().size() < m_server_pattern.size()) {
      std::ranges::copy(patterns.front(), m_server_pattern.begin());
    }
  }
}
#endif

void
ImguiOverlay::start_server_query(bool save_settings)
{
  std::string url(m_server_url.data());
  if (!thumtoo::is_remote_cache_url(url)) {
    m_server_status = "Enter an HTTP or HTTPS server URL.";
  } else {
    try {
        std::string const query = m_server_pattern[0] ? m_server_pattern.data() : "*";
      report_server_settings("Running", {url, {query}});
      auto pattern = LocatorPattern::parse(query);
      auto client = url == m_connected_server_url ? m_server_client : nullptr;
      m_save_server_settings = save_settings;
      m_server_connection = std::async(std::launch::async,
        [url = std::move(url), pattern = std::move(pattern), client = std::move(client)]() mutable {
#ifdef GALAPIX_ANDROID_SERVER
          if (!client) {
            client = std::make_shared<ServerClient>(url);
          }
          using Filter = ServerClient::ListFilter;
          auto filter = Filter::All;
          if (pattern.filter == LocatorPattern::Filter::PathPrefix) {
            if (pattern.value.empty()) return ServerCatalog{std::move(client), {}};
            pattern.value = thumtoo::file_uri_from_path(pattern.value);
            filter = Filter::Prefix;
          } else if (pattern.filter == LocatorPattern::Filter::Like) {
            filter = Filter::Like;
          }
          auto rows = client->list(filter, pattern.value, server_catalog_limit + 1);
          return ServerCatalog{std::move(client), std::move(rows)};
#else
          if (!client) {
            client = ServerClient::open_remote(
              url, ThumtooCallbackQueue::instance().make_executor());
          }
          auto rows = pattern.list(*client, server_catalog_limit + 1);
          ServerCatalog catalog{std::move(client), {}};
          catalog.rows.reserve(rows.size());
          for (auto& row : rows) {
            catalog.rows.push_back(std::move(row.uri));
          }
          return catalog;
#endif
        });
      m_server_status = "Connecting and loading images…";
    } catch (std::exception const&) {
      m_server_status = "Could not start the connection. Try again.";
    }
  }
}

void
ImguiOverlay::poll_server_connection(Viewer& viewer)
{
  if (!m_server_connection.valid()) {
    return;
  }
  if (m_server_connection.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    viewer.redraw();
    return;
  }

  try {
    auto catalog = m_server_connection.get();
    m_connected_server_url = m_server_url.data();
    m_server_client = catalog.client;
    bool const limited = catalog.rows.size() > server_catalog_limit;
    if (limited) {
      catalog.rows.resize(server_catalog_limit);
    }
    auto const added = viewer.open_server_images(catalog.client, catalog.rows);
    m_server_status = added > 0
      ? "Connected. Added " + std::to_string(added) + (added == 1 ? " image." : " images.")
      : "No viewable images matched the pattern.";
    if (m_save_server_settings) {
      ServerSettings{m_connected_server_url,
                     {m_server_pattern[0] ? m_server_pattern.data() : "*"}}.save();
    }
    if (limited) {
      m_server_status += " Results were limited to the first 50,000 matches.";
    }
  } catch (std::exception const&) {
    m_server_status = "Could not load images from the Thumtoo server. Check the URL, token and server availability.";
  }
  std::cout << m_server_status << std::endl;
  if (!m_visible || !m_server_visible) {
    notify(m_server_status);
  }
}
#endif

void
ImguiOverlay::draw_status(Viewer& viewer)
{
  if (!m_initialized) {
    return;
  }

#if defined(HAVE_THUMTOO) || defined(GALAPIX_ANDROID_SERVER)
  poll_server_connection(viewer);
#endif

  // Toasts stay visible even when Tab/F1 chrome is hidden.
  draw_toasts();

  if (!m_visible) {
    return;
  }

  ImGuiIO const& io = ImGui::GetIO();
  float const bar_w = toolbar_width(toolbar_columns(static_cast<int>(IconId::Count)));
  float const footer_y = std::max(0.0f, io.DisplaySize.y - rotation_lock_height());

  // --- Left vertical toolbar ---
  ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(bar_w, std::max(1.0f, footer_y)), ImGuiCond_Always);
  ImGuiWindowFlags const tb_flags =
    ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
    ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
    ImGuiWindowFlags_NoBringToFrontOnFocus;

  ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.08f, 0.10f, 0.92f));
  if (ImGui::Begin("##toolbar", nullptr, tb_flags)) {
    int const columns = toolbar_columns(static_cast<int>(IconId::Count));
    int button_index = 0;
    auto place_button = [&] {
      if (button_index++ % columns != 0) {
        ImGui::SameLine();
      }
    };
    auto tool_btn = [&](IconId id, char const* tip, auto&& action) {
      place_button();
      Icon const& icon = m_icons[static_cast<size_t>(id)];
      ImGui::PushID(static_cast<int>(id));
      bool pressed = false;
      ImVec2 const sz(toolbar_button_size, toolbar_button_size);
      if (icon.id) {
        ImTextureID const tex_id =
          static_cast<ImTextureID>(static_cast<std::uintptr_t>(icon.id));
        pressed = ImGui::ImageButton(tip, tex_id, sz);
      } else {
        // Fallback: first letter of tip
        char label[2] = { tip[0], '\0' };
        pressed = ImGui::Button(label, sz);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s", tip);
      }
      if (pressed) {
        action();
      }
      ImGui::PopID();
    };

    auto separate_groups = [] {
#ifndef GALAPIX_BUILTIN_ONLY
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
#endif
    };

#if defined(HAVE_THUMTOO) || defined(GALAPIX_ANDROID_SERVER)
#ifdef GALAPIX_ANDROID_SERVER
    place_button();
    float const server_button_width = ImGui::CalcTextSize("Server").x + 2.0f * ImGui::GetStyle().FramePadding.x;
#else
    float const server_button_width = -1.0f;
#endif
    if (ImGui::Button("Server", ImVec2(server_button_width, toolbar_button_size))) {
      m_server_visible = !m_server_visible;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("Connect to a Thumtoo server");
    }
    separate_groups();
#endif

    tool_btn(IconId::Pan, "Pan (p)", [&] { viewer.set_pan_tool(); });
    tool_btn(IconId::ZoomRect, "Zoom rect (z)", [&] { viewer.set_zoom_tool(); });
    tool_btn(IconId::GridTool, "Grid tool (y)", [&] { viewer.set_grid_tool(); });
    tool_btn(IconId::Move, "Move/resize (m)", [&] { viewer.set_move_resize_tool(); });

    separate_groups();
    tool_btn(IconId::Grid, "Toggle grid (g)", [&] { viewer.toggle_grid(); });
    tool_btn(IconId::GridPin, "Pin grid (f)", [&] { viewer.toggle_pinned_grid(); });

    separate_groups();
    tool_btn(IconId::LayoutRegular, "Layout regular (1)", [&] { viewer.layout_auto(); });
#ifdef GALAPIX_BUILTIN_ONLY
    tool_btn(IconId::LayoutTight, "Layout tight / fit image", [&] {
      viewer.layout_tight();
      viewer.zoom_to_selection();
    });
#else
    tool_btn(IconId::LayoutTight, "Layout tight (2)", [&] { viewer.layout_tight(); });
#endif
    tool_btn(IconId::LayoutRandom, "Layout random (3)", [&] { viewer.layout_random(); });
    tool_btn(IconId::LayoutSolve, "Solve overlaps (4)", [&] { viewer.layout_solve_overlaps(); });
    tool_btn(IconId::LayoutSpiral, "Layout spiral (5)", [&] { viewer.layout_spiral(); });
    tool_btn(IconId::LayoutVertical, "Layout vertical (6)", [&] { viewer.layout_vertical(); });

    separate_groups();
    place_button();
    panel_toggle_btn(IconId::Status, "status_toggle",
                     "Hide status", "Show status", m_status_visible);
    place_button();
    panel_toggle_btn(IconId::Help, "help_toggle",
                     "Hide help", "Show help / shortcuts", m_help_visible);
  }
  ImGui::End();

  ImGui::SetNextWindowPos(ImVec2(0.0f, footer_y), ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(bar_w, rotation_lock_height()), ImGuiCond_Always);
  if (ImGui::Begin("##rotation_lock", nullptr, tb_flags)) {
    bool const locked = viewer.rotation_locked();
    if (locked) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.45f, 0.70f, 1.0f));
    }
    if (ImGui::Button(locked ? "Unlock###touch_lock" : "Lock###touch_lock",
                      ImVec2(-1.0f, toolbar_button_size))) {
      viewer.set_rotation_locked(!locked);
    }
    if (locked) {
      ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("%s", locked ? "Unlock touch rotation" :
                        "Reset and lock touch rotation");
    }
  }
  ImGui::End();
  ImGui::PopStyleColor();

#if defined(HAVE_THUMTOO) || defined(GALAPIX_ANDROID_SERVER)
  if (m_server_visible) {
    draw_server_panel();
  }
#endif
  if (m_status_visible) {
    draw_status_panel(viewer);
  }
  if (m_help_visible) {
    draw_help_panel(viewer);
  }
}

void
ImguiOverlay::draw_status_panel(Viewer& viewer)
{
  float const bar_w = toolbar_width(toolbar_columns(static_cast<int>(IconId::Count)));
#ifdef GALAPIX_BUILTIN_ONLY
  ImGui::SetNextWindowPos(ImVec2(bar_w + 12.0f, 12.0f), ImGuiCond_Always);
  ImVec2 const display = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowSize(ImVec2(
    std::clamp(display.x - bar_w - 24.0f, 1.0f, 320.0f),
    std::clamp(display.y - 24.0f, 1.0f, 280.0f)), ImGuiCond_Always);
#else
  ImGui::SetNextWindowPos(ImVec2(bar_w + 12.0f, 12.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(320.0f, 280.0f), ImGuiCond_FirstUseEver);
#endif
  if (!ImGui::Begin("Status", &m_status_visible, ImGuiWindowFlags_NoCollapse)) {
    ImGui::End();
    return;
  }

  ViewerState const& st = viewer.get_state();
  ImGui::Text("view scale: %.4f", static_cast<double>(st.get_scale()));
  ImGui::Text("offset: (%.1f, %.1f)",
              static_cast<double>(st.get_offset().x()),
              static_cast<double>(st.get_offset().y()));

  if (Workspace* ws = viewer.get_workspace()) {
    int requests = 0, uploads = 0, cache_entries = 0;
    ws->tile_load_stats(requests, uploads, cache_entries);
    ImGui::Separator();
    ImGui::Text("tiles");
    ImGui::Text("  queued requests: %d", requests);
    ImGui::Text("  pending uploads: %d", uploads);
    ImGui::Text("  cells:           %d", cache_entries);
    auto const& cache = ws->tile_cache_stats();
    constexpr double mib = 1024.0 * 1024.0;
    ImGui::Text("  CPU pixels: %.1f / %.0f MiB",
                cache.pixel_bytes / mib, cache.pixel_budget / mib);
    ImGui::Text("  GPU est.: %.1f / %.0f MiB",
                cache.texture_bytes / mib, cache.texture_budget / mib);
    ImGui::Text("  evicted: %llu tiles, %llu textures",
                static_cast<unsigned long long>(cache.tiles_evicted),
                static_cast<unsigned long long>(cache.textures_evicted));
#ifndef GALAPIX_BUILTIN_ONLY
    ImGui::Text("  tile_debug: %s  (key toggles overlay colours)",
                galapix::ImageTiles::tile_debug() ? "ON" : "off");
    ImGui::TextWrapped(
      "Press 'l' (print_state) for the tile status of every visible image "
      "that is not complete, with the failure reason.");
#endif

    int loading = 0, complete = 0, degraded = 0, error = 0;
    ws->tile_phase_stats(loading, complete, degraded, error);
    ImGui::Separator();
    ImGui::Text("visible images");
    ImGui::Text("  loading=%d  complete=%d  degraded=%d  error=%d",
                loading, complete, degraded, error);
  }

  ImGui::End();
}

void
ImguiOverlay::draw_help_panel(Viewer&)
{
  float const bar_w = toolbar_width(toolbar_columns(static_cast<int>(IconId::Count)));
#ifdef GALAPIX_BUILTIN_ONLY
  ImVec2 const display = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos(ImVec2(bar_w + 12.0f, 12.0f), ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(
    std::clamp(display.x - bar_w - 24.0f, 1.0f, 420.0f),
    std::clamp(display.y - 24.0f, 1.0f, 180.0f)), ImGuiCond_Always);
  if (ImGui::Begin("Help", &m_help_visible, ImGuiWindowFlags_NoCollapse)) {
    ImGui::TextWrapped("Swipe left on the toolbar to hide it. Swipe right from the left edge to show it.");
    ImGui::TextWrapped("Select Pan to drag the image. Pinch with two fingers in any tool.");
    ImGui::TextWrapped("Tap Layout tight to fit the image, or Status to see tile loading.");
    ImGui::TextWrapped("Zoom rect, Grid tool, and Move use a one-finger drag.");
  }
  ImGui::End();
#else
  // Place help a bit lower / right of status so both can stay open.
  ImGui::SetNextWindowPos(ImVec2(bar_w + 12.0f, 300.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(420.0f, 480.0f), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Help / Shortcuts", &m_help_visible, ImGuiWindowFlags_NoCollapse)) {
    ImGui::End();
    return;
  }

  ImGui::TextWrapped(
    "Click a key row to run the action (same as the keyboard shortcut). "
    "Chrome-only and mouse bindings are listed but not clickable.");

  if (ImGui::BeginTable("shortcuts", 2,
                        ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
                        ImGuiTableFlags_SizingStretchProp,
                        ImVec2(-1.0f, 0.0f))) {
    ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, 110.0f);
    ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch);

    auto section = [](char const* title) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextDisabled("%s", title);
      ImGui::TableSetColumnIndex(1);
      ImGui::TextUnformatted("");
    };

    // Non-actionable reference row (chrome / mouse / app-shell keys).
    auto info_row = [](char const* key, char const* desc) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextUnformatted(key);
      ImGui::TableSetColumnIndex(1);
      ImGui::TextUnformatted(desc);
    };

    // Clickable row: Selectable on the key triggers the Viewer action.
    auto action_row = [](char const* key, char const* desc, auto&& action) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::PushID(key);
      bool const clicked = ImGui::Selectable(key, false);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("Click to run: %s", desc);
      }
      ImGui::TableSetColumnIndex(1);
      ImGui::TextUnformatted(desc);
      if (clicked) {
        action();
      }
      ImGui::PopID();
    };

    section("Chrome");
    info_row("Tab / F1", "Show/hide toolbar (+ panels)");
    info_row("Touch swipe", "Left on toolbar to hide, right from left edge to show");
    info_row("Status btn", "Show/hide Status panel");
    info_row("Help btn", "Show/hide this Help panel");

    section("Mouse");
    info_row("LMB / MMB / RMB", "Tools of the current tool set (see Tools)");
    info_row("Wheel", "Zoom toward cursor");
    info_row("Home / End held", "Zoom in / out");
    info_row("Shift held", "Rotate view with the mouse");

    // Keyboard: the table AppViewer handles keys with, grouped
    if (m_key_bindings) {
      std::vector<std::string_view> groups;
      for (KeyBinding const& binding : *m_key_bindings) {
        if (std::find(groups.begin(), groups.end(), binding.group) == groups.end()) {
          groups.push_back(binding.group);
        }
      }
      for (std::string_view const group : groups) {
        section(std::string(group).c_str());
        for (KeyBinding const& binding : *m_key_bindings) {
          if (binding.group == group) {
            action_row(binding.label, binding.description, binding.action);
          }
        }
      }
    }

    ImGui::EndTable();
  }

  ImGui::End();
#endif
}

void
ImguiOverlay::end_frame()
{
  if (!m_initialized) {
    return;
  }
  ImGui::Render();
  ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

bool
ImguiOverlay::want_capture_mouse() const
{
  return m_initialized && m_visible && ImGui::GetIO().WantCaptureMouse;
}

bool
ImguiOverlay::want_capture_keyboard() const
{
  return m_initialized && m_visible && ImGui::GetIO().WantTextInput;
}

} // namespace galapix

/* EOF */
