// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "galapix/viewer.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <surf/plugins/stb.hpp>
#include <thumtoo/uri.hpp>

#include "galapix/job_tile_backend.hpp"
#include "galapix/workspace.hpp"
#include "remote_cache.hpp"

namespace galapix {
namespace {

class ServerTileJob final : public Job
{
public:
  ServerTileJob(JobHandle const& handle, std::shared_ptr<thumtoo::RemoteCache> server,
                std::string uri, int scale, Vector2i pos, std::function<void(Tile)> callback) :
    Job(handle),
    m_server(std::move(server)),
    m_uri(std::move(uri)),
    m_scale(scale),
    m_pos(pos),
    m_callback(std::move(callback))
  {}

  void run() override
  {
    auto result = m_server->fetch_tile_blob(m_uri, m_scale, m_pos.x(), m_pos.y());
    if (is_aborted()) return;
    if (result.status == thumtoo::TileStatus::Unavailable) {
      m_callback(Tile{});
    } else if (result.tile) {
      auto surface = surf::stb::load_from_mem(result.tile->bytes);
      m_callback(Tile(m_scale, m_pos, surface));
    } else {
      throw std::runtime_error(result.error);
    }
  }

private:
  std::shared_ptr<thumtoo::RemoteCache> m_server;
  std::string m_uri;
  int m_scale;
  Vector2i m_pos;
  std::function<void(Tile)> m_callback;
};

class ServerTileProvider final : public TileProvider
{
public:
  ServerTileProvider(JobManager& jobs, std::shared_ptr<thumtoo::RemoteCache> server,
                     thumtoo::RemoteInfo const& info, thumtoo::Size size) :
    m_jobs(jobs),
    m_server(std::move(server)),
    m_uri(info.uri),
    m_size(size.width, size.height),
    m_min_scale(0),
    m_max_scale(0)
  {
    for (int extent = std::max(size.width, size.height); extent > 256; extent /= 2) {
      ++m_max_scale;
    }
    if (info.coverage) {
      m_max_scale = std::max(m_max_scale, info.coverage->max_scale);
      m_min_scale = std::min(m_max_scale, info.coverage->min_scale);
    }
  }

  std::shared_ptr<thumtoo::lod::TileBackend> create_backend() override
  {
    return std::make_shared<JobTileBackend>(
      m_jobs, m_min_scale, m_max_scale,
      [server = m_server, uri = m_uri](JobHandle const& handle, int scale, Vector2i const& pos,
                                      std::function<void(Tile)> const& callback) {
        return std::make_shared<ServerTileJob>(handle, server, uri, scale, pos, callback);
      });
  }

  std::string get_loader_key() const override
  {
    return std::to_string(reinterpret_cast<std::uintptr_t>(m_server.get())) + ':' + m_uri;
  }

  int get_min_scale() const override { return m_min_scale; }
  int get_max_scale() const override { return m_max_scale; }
  int get_tilesize() const override { return 256; }
  Size get_size() const override { return m_size; }

private:
  JobManager& m_jobs;
  std::shared_ptr<thumtoo::RemoteCache> m_server;
  std::string m_uri;
  Size m_size;
  int m_min_scale;
  int m_max_scale;
};

} // namespace

std::size_t
Viewer::open_server_images(std::shared_ptr<thumtoo::RemoteCache> const& server,
                           std::vector<thumtoo::RemoteInfo> const& rows)
{
  std::size_t added = 0;
  for (auto const& row : rows) {
    if (!row.meta || !row.meta->size || thumtoo::is_content_id_uri(row.uri) ||
        !thumtoo::parse_location(row.uri)) {
      continue;
    }
    auto const size = *row.meta->size;
    if (size.width <= 0 || size.height <= 0) {
      continue;
    }
    m_workspace->add_image(URL::from_string(row.uri),
                           std::make_shared<ServerTileProvider>(m_job_manager, server, row, size));
    ++added;
  }
  if (added > 0) {
    layout_tight();
    zoom_to_selection();
    redraw();
  }
  return added;
}

} // namespace galapix
