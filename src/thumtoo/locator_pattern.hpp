// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <string>
#include <utility>

namespace galapix {

struct LocatorPattern
{
  enum class Filter { All, PathPrefix, Like };

  Filter filter;
  std::string value;

  static LocatorPattern parse(std::string pattern)
  {
    if (pattern == "*") {
      return {Filter::All, {}};
    }
    if (pattern.starts_with("file://")) {
      return {Filter::PathPrefix, pattern.substr(7)};
    }
    if (pattern.starts_with('/')) {
      return {Filter::PathPrefix, std::move(pattern)};
    }
    std::replace(pattern.begin(), pattern.end(), '*', '%');
    std::replace(pattern.begin(), pattern.end(), '?', '_');
    return {Filter::Like, std::move(pattern)};
  }

  template<typename Client>
  auto list(Client const& client, int limit) const
  {
    switch (filter) {
      case Filter::PathPrefix:
        return client.list_locators_by_outer_path_prefix(value, limit);
      case Filter::Like:
        return client.list_locators_like(value, limit);
      case Filter::All:
        return client.list_locators(limit);
    }
    return client.list_locators(limit);
  }
};

} // namespace galapix
