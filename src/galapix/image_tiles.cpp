// Galapix - an image viewer for large image collections
// Copyright (C) 2026 Ingo Ruhnke <grumbel@gmail.com>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

#include "galapix/image_tiles.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <optional>
#include <unordered_set>
#include <vector>

#include <logmich/log.hpp>
#include <surf/color.hpp>
#include <surf/pixel_format.hpp>
#include <surf/software_surface.hpp>
#ifdef HAVE_THUMTOO
#include <thumtoo/client.hpp>
#include <thumtoo/lqip.hpp>
#endif
#include <wstdisplay/canvas.hpp>
#include <wstdisplay/device.hpp>

#include "galapix/tile_lod.hpp"
#include "galapix/viewer.hpp"
#include "thumtoo/thumtoo_tile_provider.hpp"

namespace galapix {

namespace lod = thumtoo::lod;

bool ImageTiles::s_tile_debug = false;
bool ImageTiles::s_requests_enabled = true;
int ImageTiles::s_frame_uploads = 0;
int ImageTiles::s_frame_upload_budget = 0;
std::uint64_t ImageTiles::s_frame = 0;

namespace {

/** Retry an LQIP that is not in the thumtoo cache yet (it is written
    while tiles are encoded) */
#ifdef HAVE_THUMTOO
constexpr auto kLqipRetry = std::chrono::milliseconds(500);
#endif

#ifdef __ANDROID__
constexpr int kOverviewSize = 32;
#endif

surf::Color const kPlaceholderColor = surf::Color::from_rgb888(155, 0, 155);

TextureSurfacePtr
texture_from_surface(wstdisplay::Device& device, surf::SoftwareSurface const& image)
{
  // Exact size, clamped: linear filtering never samples outside the cell.
  wstdisplay::Unique<wstdisplay::Texture> texture =
    device.create_texture(image, {.filter = wstdisplay::TextureFilter::Linear});
  wstdisplay::Surface const surface(texture, image.get_size());
  return std::make_shared<TextureSurface const>(std::move(texture), surface);
}

TextureSurfacePtr
texture_from_rgba(wstdisplay::Device& device, int width, int height, std::uint8_t const* rgba)
{
  surf::SoftwareSurface image = surf::SoftwareSurface::create(surf::PixelFormat::RGBA8,
                                                              geom::isize(width, height));
  size_t const row_bytes = static_cast<size_t>(width) * 4;
  for (int y = 0; y < height; ++y) {
    std::memcpy(image.get_row_data(y), rgba + row_bytes * static_cast<size_t>(y), row_bytes);
  }

  return texture_from_surface(device, image);
}

#ifdef __ANDROID__
TextureSurfacePtr
texture_from_overview(wstdisplay::Device& device, lod::TileBitmap const& bitmap)
{
  int const longest = std::max(bitmap.width, bitmap.height);
  if (longest <= kOverviewSize) {
    return texture_from_rgba(device, bitmap.width, bitmap.height, bitmap.bytes.data());
  }
  int const width = std::max(1, bitmap.width * kOverviewSize / longest);
  int const height = std::max(1, bitmap.height * kOverviewSize / longest);
  auto image = surf::SoftwareSurface::create(surf::PixelFormat::RGBA8, geom::isize(width, height));
  for (int y = 0; y < height; ++y) {
    auto* row = static_cast<std::uint8_t*>(image.get_row_data(y));
    int const top = y * bitmap.height / height;
    int const bottom = (y + 1) * bitmap.height / height;
    for (int x = 0; x < width; ++x) {
      int const left = x * bitmap.width / width;
      int const right = (x + 1) * bitmap.width / width;
      std::array<unsigned, 4> sum{};
      for (int src_y = top; src_y < bottom; ++src_y) {
        auto const* src = bitmap.bytes.data() + (src_y * bitmap.width + left) * 4;
        for (int src_x = left; src_x < right; ++src_x, src += 4) {
          for (std::size_t channel = 0; channel < sum.size(); ++channel) {
            sum[channel] += src[channel];
          }
        }
      }
      unsigned const samples = static_cast<unsigned>((bottom - top) * (right - left));
      for (std::size_t channel = 0; channel < sum.size(); ++channel) {
        row[x * 4 + channel] = static_cast<std::uint8_t>(sum[channel] / samples);
      }
    }
  }
  return texture_from_surface(device, image);
}
#endif

Rectf
to_world(lod::RectF const& content, Rectf const& image_rect, float image_scale)
{
  return Rectf(geom::fpoint(image_rect.left() + static_cast<float>(content.x) * image_scale,
                            image_rect.top() + static_cast<float>(content.y) * image_scale),
               geom::fsize(static_cast<float>(content.w) * image_scale,
                           static_cast<float>(content.h) * image_scale));
}

Rectf
to_rectf(lod::RectF const& r)
{
  return Rectf(geom::fpoint(static_cast<float>(r.x), static_cast<float>(r.y)),
               geom::fsize(static_cast<float>(r.w), static_cast<float>(r.h)));
}

/** Semi-transparent tint for the pyramid scale of the drawn pixels.
    Successive scales get distinct hues; the exact target scale is pulled
    toward green. */
surf::Color
debug_fill_for_scale(int tile_scale, int target_scale)
{
  static constexpr uint8_t kPalette[][3] = {
    {  40, 200,  80 }, // 0 green
    {  60, 180, 220 }, // 1 cyan
    {  80, 120, 255 }, // 2 blue
    { 160, 100, 255 }, // 3 violet
    { 220,  80, 200 }, // 4 magenta
    { 240,  90,  90 }, // 5 red
    { 240, 150,  50 }, // 6 orange
    { 230, 210,  40 }, // 7 yellow
    { 160, 220,  50 }, // 8 lime
    {  50, 210, 160 }, // 9 teal
    { 100, 160, 240 }, // 10 light blue
    { 200, 120, 160 }, // 11 rose
  };
  constexpr int n = static_cast<int>(sizeof(kPalette) / sizeof(kPalette[0]));
  int idx = tile_scale % n;
  if (idx < 0) {
    idx += n;
  }

  uint8_t r = kPalette[idx][0];
  uint8_t g = kPalette[idx][1];
  uint8_t b = kPalette[idx][2];

  if (tile_scale == target_scale) {
    r = static_cast<uint8_t>(r / 2);
    g = static_cast<uint8_t>(std::min(255, g + 40));
    b = static_cast<uint8_t>(b / 2);
  }

  return surf::Color::from_rgba8888(r, g, b, 90);
}

void
draw_debug_overlay(wstdisplay::Canvas& canvas, Rectf const& rect, lod::DrawCommand const& cmd,
                   int target_scale, float line_width)
{
  switch (cmd.kind)
  {
    case lod::DrawKind::ExactTile:
    case lod::DrawKind::CoarserTile:
      {
        surf::Color const fill = debug_fill_for_scale(cmd.src_key.scale, target_scale);
        canvas.fill_rect(rect, fill);
        canvas.draw_rect(rect, surf::Color::from_rgba8888(fill.r8(), fill.g8(), fill.b8(), 255), line_width);
      }
      break;

    case lod::DrawKind::Underlay:
    case lod::DrawKind::Empty:
      canvas.fill_rect(rect, surf::Color::from_rgba8888(155, 0, 155, 70));
      canvas.draw_rect(rect, kPlaceholderColor, line_width);
      break;
  }
}

} // namespace

ImageTiles::ImageTiles(TileProviderPtr const& provider) :
  m_provider(provider),
  m_loader(tile_lod::loader_for(*provider)),
  m_session(std::make_unique<lod::TileSession>(m_loader)),
  m_plan(),
  m_textures(),
  m_lqip(),
  m_next_lqip_try(),
  m_visible(false)
{
  m_session->set_content_size(provider->get_size().width(), provider->get_size().height(),
                              provider->get_min_scale());
  m_session->set_on_change([] {
    if (Viewer* viewer = Viewer::current()) {
      viewer->redraw();
    }
  });
}

ImageTiles::~ImageTiles()
{
}

void
ImageTiles::begin_frame(int max_uploads)
{
  ++s_frame;
  s_frame_uploads = 0;
  s_frame_upload_budget = max_uploads;
}

void
ImageTiles::update(wstdisplay::Device& device, Rectf const& image_rect, float image_scale,
                   Rectf const& cliprect, float zoom)
{
  if (!geom::intersects(image_rect, cliprect) || image_scale <= 0.0f) {
    hide();
    return;
  }

  Rectf const visible = geom::intersection(image_rect, cliprect);
  lod::Viewport viewport;
  viewport.content_rect = {
    static_cast<double>((visible.left() - image_rect.left()) / image_scale),
    static_cast<double>((visible.top() - image_rect.top()) / image_scale),
    static_cast<double>(visible.width() / image_scale),
    static_cast<double>(visible.height() / image_scale)
  };
  viewport.device_per_content = static_cast<double>(zoom * image_scale);

  m_visible = true;
#ifdef HAVE_THUMTOO
  poll_lqip(device);
#endif
#ifdef __ANDROID__
  bool const small = std::max(image_rect.width(), image_rect.height()) * zoom <= kOverviewSize;
  if (small && !m_lqip.texture && s_frame_upload_budget > 0) {
    // The coarsest cell covers the image. Keep only a compact texture once
    // it arrives, so thousands of on-screen thumbnails don't pin full tiles.
    auto const* cell = m_loader->find({m_session->max_scale(), 0, 0});
    if (cell && cell->ready() && cell->bitmap.codec == "rgba8") {
      set_lqip(texture_from_overview(device, cell->bitmap));
    }
  }
  m_show_overview = small && static_cast<bool>(m_lqip.texture);
#endif

  if (m_lqip.texture) {
    m_lqip.last_frame = s_frame;
  }
  m_session->set_passive(!s_requests_enabled || m_show_overview);
  if (m_show_overview) {
    m_plan = {};
    return;
  }
  m_session->set_viewport(viewport);
  m_plan = m_session->draw_plan();
  upload_textures(device);
}

void
ImageTiles::hide()
{
  if (m_visible) {
    m_visible = false;
    m_show_overview = false;
    m_session->clear_demand();
    m_plan = {};
  }
}

void
ImageTiles::upload_textures(wstdisplay::Device& device)
{
  // Textures follow the loader: evicted or invalidated cells go.
  for (auto it = m_textures.begin(); it != m_textures.end();) {
    lod::TileCell const* cell = m_loader->find(it->first);
    if (cell && cell->ready()) {
      ++it;
    } else {
      m_texture_bytes -= it->second.texture->rgba_bytes();
      it = m_textures.erase(it);
    }
  }

  for (lod::DrawCommand const& cmd : m_plan.commands)
  {
    if (cmd.kind != lod::DrawKind::ExactTile && cmd.kind != lod::DrawKind::CoarserTile) {
      continue;
    }

    m_loader->touch(cmd.src_key);
    if (auto it = m_textures.find(cmd.src_key); it != m_textures.end()) {
      it->second.last_frame = s_frame;
      continue;
    }
    if (s_frame_upload_budget <= 0) {
      continue;
    }

    lod::TileCell const* cell = m_loader->find(cmd.src_key);
    if (!cell || !cell->ready() || cell->bitmap.codec != "rgba8") {
      continue;
    }

    auto texture = texture_from_rgba(device, cell->bitmap.width, cell->bitmap.height,
                                     cell->bitmap.bytes.data());
    m_texture_bytes += texture->rgba_bytes();
    m_textures.emplace(cmd.src_key, CachedTexture{std::move(texture), s_frame});
    record_upload();
  }
}

void
ImageTiles::record_upload()
{
  ++s_frame_uploads;
  if (--s_frame_upload_budget == 0) {
    // Keep frames coming until the upload backlog is gone.
    if (Viewer* viewer = Viewer::current()) {
      viewer->redraw();
    }
  }
}

void
ImageTiles::set_lqip(TextureSurfacePtr texture)
{
  m_lqip = {std::move(texture), s_frame};
  m_texture_bytes += m_lqip.texture->rgba_bytes();
  m_session->set_has_lqip(true);
  record_upload();
}

#ifdef HAVE_THUMTOO
void
ImageTiles::poll_lqip(wstdisplay::Device& device)
{
  if (m_lqip.texture || s_frame_upload_budget <= 0) {
    return;
  }

  auto const* provider = dynamic_cast<ThumtooTileProvider const*>(m_provider.get());
  if (!provider) {
    return;
  }

  auto const now = std::chrono::steady_clock::now();
  if (now < m_next_lqip_try) {
    return;
  }
  m_next_lqip_try = now + kLqipRetry;

  auto const hash = provider->client()->get_lqip(provider->uri());
  if (!hash) {
    return;
  }

  auto const img = thumtoo::lqip_decode_rgba(
    std::span<std::uint8_t const>(hash->data(), hash->size()));
  if (!img || img->width <= 0 || img->height <= 0 ||
      img->rgba.size() < static_cast<size_t>(img->width) * static_cast<size_t>(img->height) * 4) {
    log_debug("ImageTiles: LQIP decode failed for {}", provider->uri());
    return;
  }

  set_lqip(texture_from_rgba(device, img->width, img->height, img->rgba.data()));
}

#endif

TextureSurfacePtr
ImageTiles::texture_for(lod::TileKey const& key) const
{
  auto it = m_textures.find(key);
  return it != m_textures.end() ? it->second.texture : TextureSurfacePtr();
}

void
ImageTiles::draw(wstdisplay::Canvas& canvas, Rectf const& image_rect, float image_scale,
                 float zoom) const
{
  int const content_w = m_session->content_w();
  int const content_h = m_session->content_h();
  if (content_w <= 0 || content_h <= 0) {
    return;
  }

  if (m_show_overview && m_lqip.texture) {
    canvas.draw(m_lqip.texture->get(), image_rect);
    return;
  }

  // Nothing to show yet: placeholder for the whole image.
  if (!m_plan.any_tile && !m_lqip.texture) {
    canvas.fill_rect(image_rect, kPlaceholderColor);
  }

  auto draw_lqip = [&](lod::RectF const& content, Rectf const& dst) {
    if (!m_lqip.texture) {
      return;
    }
    float const sx = m_lqip.texture->get_width() / static_cast<float>(content_w);
    float const sy = m_lqip.texture->get_height() / static_cast<float>(content_h);
    canvas.draw(m_lqip.texture->get().region(Rectf(geom::fpoint(static_cast<float>(content.x) * sx,
                                                        static_cast<float>(content.y) * sy),
                                           geom::fsize(static_cast<float>(content.w) * sx,
                                                       static_cast<float>(content.h) * sy))),
                dst);
  };

  for (lod::DrawCommand const& cmd : m_plan.commands)
  {
    Rectf const dst = to_world(cmd.dst_content, image_rect, image_scale);

    switch (cmd.kind)
    {
      case lod::DrawKind::ExactTile:
      case lod::DrawKind::CoarserTile:
        if (TextureSurfacePtr const texture = texture_for(cmd.src_key)) {
          canvas.draw(texture->get().region(to_rectf(cmd.src_uv)), dst);
        } else {
          // Ready but not uploaded yet (per-frame upload budget)
          draw_lqip(cmd.dst_content, dst);
        }
        break;

      case lod::DrawKind::Underlay:
        draw_lqip(cmd.dst_content, dst);
        break;

      case lod::DrawKind::Empty:
        break;
    }

    if (s_tile_debug) {
      draw_debug_overlay(canvas, dst, cmd, m_plan.target_scale, 1.0f / zoom);
    }
  }
}

void
ImageTiles::clear()
{
  release_textures();
  m_plan = {};
  m_loader->invalidate("cache cleared");
}

void
ImageTiles::release_textures()
{
  m_textures.clear();
  m_lqip = {};
  m_texture_bytes = 0;
  m_next_lqip_try = {};
  m_session->set_has_lqip(false);
}

ImageTiles::CacheStats::CacheStats()
{
  constexpr std::size_t mib = 1024 * 1024;
#ifdef __ANDROID__
  pixel_budget = 48 * mib;
  texture_budget = 32 * mib;
#else
  pixel_budget = 256 * mib;
  texture_budget = 256 * mib;
#endif
}

void
ImageTiles::trim_caches(std::span<ImageTiles* const> images, std::uint64_t previous_use,
                        CacheStats& stats)
{
  std::vector<lod::TileLoader*> loaders;
  loaders.reserve(images.size());
  stats.pixel_bytes = 0;
  stats.texture_bytes = 0;
  for (ImageTiles const* image : images) {
    loaders.push_back(image->m_loader.get());
    stats.texture_bytes += image->m_texture_bytes;
  }
  std::sort(loaders.begin(), loaders.end(), std::less<lod::TileLoader*>{});
  loaders.erase(std::unique(loaders.begin(), loaders.end()), loaders.end());
  for (auto const* loader : loaders) {
    stats.pixel_bytes += loader->ready_bytes();
  }

  if (stats.pixel_bytes > stats.pixel_budget) {
    struct Victim
    {
      lod::TileLoader* loader;
      lod::TileKey key;
      std::uint64_t last_used;
      std::size_t bytes;
    };
    std::vector<Victim> victims;
    for (auto* loader : loaders) {
      for (auto const& [key, cell] : loader->cells()) {
        // Draw-plan fallbacks and passive views can use undemanded cells.
        if (cell.ready() && cell.last_used <= previous_use && !loader->is_demanded(key)) {
          victims.push_back({loader, key, cell.last_used, cell.bitmap.bytes.size()});
        }
      }
    }
    std::sort(victims.begin(), victims.end(), [](auto const& a, auto const& b) {
      return a.last_used < b.last_used;
    });
    std::unordered_set<lod::TileLoader*> changed;
    for (auto const& victim : victims) {
      if (stats.pixel_bytes <= stats.pixel_budget) {
        break;
      }
      if (victim.loader->evict_ready(victim.key)) {
        stats.pixel_bytes -= victim.bytes;
        ++stats.tiles_evicted;
        changed.insert(victim.loader);
      }
    }
    for (auto* loader : changed) {
      loader->notify_views();
    }
  }

  if (stats.texture_bytes > stats.texture_budget) {
    struct Victim
    {
      ImageTiles* image;
      std::optional<lod::TileKey> key;  // LQIP has no tile key
      std::uint64_t last_frame;
    };
    std::vector<Victim> victims;
    for (ImageTiles* image : images) {
      for (auto const& [key, entry] : image->m_textures) {
        if (entry.last_frame != s_frame) {
          victims.push_back({image, key, entry.last_frame});
        }
      }
      auto const& lqip = image->m_lqip;
      if (lqip.texture && lqip.last_frame != s_frame) {
        victims.push_back({image, std::nullopt, lqip.last_frame});
      }
    }
    std::sort(victims.begin(), victims.end(), [](auto const& a, auto const& b) {
      return a.last_frame < b.last_frame;
    });
    for (auto const& victim : victims) {
      if (stats.texture_bytes <= stats.texture_budget) {
        break;
      }

      auto& image = *victim.image;
      std::size_t bytes;
      if (victim.key) {
        auto const it = image.m_textures.find(*victim.key);
        bytes = it->second.texture->rgba_bytes();
        image.m_textures.erase(it);
      } else {
        bytes = image.m_lqip.texture->rgba_bytes();
        image.m_lqip = {};
        image.m_next_lqip_try = {};
        image.m_session->set_has_lqip(false);
      }
      image.m_texture_bytes -= bytes;
      stats.texture_bytes -= bytes;
      ++stats.textures_evicted;
    }
  }
}

ImageTiles::Stats
ImageTiles::stats() const
{
  Stats stats;
  stats.cells = static_cast<int>(m_loader->cells().size());
  stats.queued = m_loader->queued_count();
  stats.ready = static_cast<int>(m_loader->ready_count());
  stats.textures = static_cast<int>(m_textures.size());
  for (lod::DrawCommand const& cmd : m_plan.commands) {
    if ((cmd.kind == lod::DrawKind::ExactTile || cmd.kind == lod::DrawKind::CoarserTile) &&
        !m_textures.count(cmd.src_key)) {
      stats.pending_uploads += 1;
    }
  }
  stats.phase = m_show_overview ? lod::TileSession::Phase::Complete : m_session->phase();
  return stats;
}

std::string
ImageTiles::status_line() const
{
  return m_session->status_line();
}

} // namespace galapix

/* EOF */
