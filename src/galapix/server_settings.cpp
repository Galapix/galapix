// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "galapix/server_settings.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <unistd.h>

#ifdef __ANDROID__
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_system.h>
#endif

namespace galapix {
namespace {

void report(std::string const& message)
{
  std::cout << message << std::flush;
#ifdef __ANDROID__
  SDL_Log("%s", message.c_str());
#endif
}

std::filesystem::path settings_path()
{
#ifdef __ANDROID__
  if (auto const* directory = SDL_GetAndroidInternalStoragePath()) {
    return std::filesystem::path(directory) / "server.conf";
  }
#else
  if (auto const* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
    std::filesystem::path const directory(xdg);
    if (directory.is_absolute()) {
      return directory / "galapix" / "server.conf";
    }
  }
  if (auto const* home = std::getenv("HOME"); home && *home) {
    return std::filesystem::path(home) / ".config" / "galapix" / "server.conf";
  }
#endif
  return {};
}

} // namespace

ServerSettings
ServerSettings::load()
{
  auto const path = settings_path();
  if (path.empty()) {
    return {};
  }

  std::ifstream in(path);
  if (!in) {
    std::error_code error;
    if (std::filesystem::exists(path, error) || error) {
      std::cout << "Could not read Galapix server settings from " << path << std::endl;
    }
    return {};
  }

  ServerSettings settings;
  if (in >> std::ws && in.peek() == '"' && in >> std::quoted(settings.cache)) {
    for (std::string pattern; in >> std::ws && !in.eof();) {
      if (in.peek() != '"' || !(in >> std::quoted(pattern))) {
        break;
      }
      settings.patterns.push_back(std::move(pattern));
    }
    if (in.eof() && !in.fail()) {
      return settings;
    }
  }

  std::cout << "Could not parse Galapix server settings from " << path << std::endl;
  return {};
}

void
ServerSettings::save() const
{
  auto const path = settings_path();
  if (path.empty()) {
    std::cout << "Could not save Galapix server settings. No settings directory is available."
              << '\n';
    return;
  }

  std::ostringstream out;
  out << std::quoted(cache) << '\n';
  for (auto const& pattern : patterns) {
    out << std::quoted(pattern) << '\n';
  }
  auto const contents = out.str();

  // mkstemp keeps the file private because a server URL can contain a token.
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  auto temporary = path.string() + ".XXXXXX";
  int const fd = error ? -1 : mkstemp(temporary.data());
  if (fd >= 0) {
    auto* file = fdopen(fd, "w");
    bool written = false;
    if (file) {
      written = std::fwrite(contents.data(), 1, contents.size(), file) == contents.size();
      written = std::fclose(file) == 0 && written;
    } else {
      close(fd);
    }
    if (written) {
      std::filesystem::rename(temporary, path, error);
      if (!error) {
        report("Saved Galapix server and query settings to " + path.string() + '\n');
        return;
      }
    }
    std::filesystem::remove(temporary, error);
  }
  std::cout << "Could not save Galapix server settings to " << path << std::endl;
}

void
report_server_settings(char const* action, ServerSettings const& settings)
{
  std::ostringstream message;
  if (settings.cache.starts_with("http://") || settings.cache.starts_with("https://")) {
    auto const end = settings.cache.find_first_of("?#");
    auto const base = settings.cache.substr(0, end);
    auto const authority = base.find("://") + 3;
    auto const slash = base.find('/', authority);
    auto const credentials = base.rfind('@', slash);
    message << action << " Thumtoo server "
              << (credentials < slash ? base.substr(0, authority) + base.substr(credentials + 1)
                                      : base)
              << '\n';
  } else if (!settings.cache.empty()) {
    message << action << " Thumtoo cache " << std::quoted(settings.cache) << '\n';
  }

  for (auto const& pattern : settings.patterns) {
    message << action << " Thumtoo query " << std::quoted(pattern) << '\n';
  }
  if (!message.view().empty()) {
    report(message.str());
  }
}

} // namespace galapix
