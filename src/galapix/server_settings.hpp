// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace galapix {

struct ServerSettings
{
  std::string cache{};
  std::vector<std::string> patterns{};

  static ServerSettings load();
  void save() const;
};

void report_server_settings(char const* action, ServerSettings const& settings);

} // namespace galapix
